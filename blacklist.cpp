/*
 * blacklist.cpp - Fehlversuch-Zaehler und persistente IP-Blacklist (TW-Mailer Pro)
 *
 * Alles liegt in EINER Textdatei (db_path), eine Zeile pro Eintrag:
 *   F <user> <ip> <anzahl>              Fehlversuche von (user, ip)
 *   B <ip> <ablauf-in-unixzeit>         IP gesperrt bis zu diesem Zeitpunkt
 *
 * Warum eine Datei und nicht eine Variable im Server: Jeder Client wird in einem
 * eigenen Prozess (fork) bedient. Ein Zaehler im Prozess waere bei jeder neuen
 * Verbindung wieder 0, und die Sperre ginge beim Neustart verloren.
 *
 * Synchronisation: Alle Funktionen laufen nach dem Muster
 *   Lock (exklusiv) -> Datei laden -> abgelaufene Sperren entfernen -> aendern -> speichern
 * Der Lock liegt auf einer eigenen Datei (<db_path>.lock). Gespeichert wird in
 * <db_path>.tmp und dann per rename() eingehaengt, damit die Datenbank nie
 * halb geschrieben ist (auch nicht bei einem Absturz).
 */
#include "auth.h"
#include "common.h"

#include <cerrno>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

/* ---------- Datenmodell ---------- */

struct Failure {
    std::string user;
    std::string ip;
    int         count;
};

struct Block {
    std::string ip;
    long long   expires;   // Unixzeit in Sekunden
};

struct Database {
    std::vector<Failure> failures;
    std::vector<Block>   blocks;
};

/* ---------- Lock (RAII) ---------- */

/* flock() auf eine Datei, solange das Objekt lebt (close() gibt den Lock frei). */
class FileLock {
public:
    explicit FileLock(const std::string& path)
    {
        fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd_ < 0) {
            return;
        }
        while (::flock(fd_, LOCK_EX) < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd_);
            fd_ = -1;
            return;
        }
    }

    ~FileLock()
    {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

    bool ok() const { return fd_ >= 0; }

private:
    int fd_ = -1;
};

/* ---------- Laden, Bereinigen, Speichern ---------- */

/* Eine IP ist hier ein Text ohne Leerzeichen (inet_ntop liefert so etwas). */
bool plausible_ip(const std::string& ip)
{
    if (ip.empty() || ip.size() > 64) {
        return false;
    }
    for (char c : ip) {
        if (c <= ' ' || c == 127) {
            return false;
        }
    }
    return true;
}

/*
 * Liest die Datei. Fehlt sie, ist die Datenbank leer (true).
 * Kaputte oder unbekannte Zeilen werden uebersprungen, damit eine beschaedigte
 * Zeile nicht alle Logins blockiert.
 */
bool load(const std::string& db_path, Database& db)
{
    db.failures.clear();
    db.blocks.clear();

    std::ifstream in(db_path);
    if (!in) {
        return !fs::exists(db_path);    // fehlt: ok (leer), sonst Lesefehler
    }

    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string kind;
        fields >> kind;

        if (kind == "F") {
            Failure f;
            if (fields >> f.user >> f.ip >> f.count &&
                is_valid_name(f.user) && plausible_ip(f.ip) && f.count > 0) {
                db.failures.push_back(f);
            }
        } else if (kind == "B") {
            Block b;
            if (fields >> b.ip >> b.expires && plausible_ip(b.ip)) {
                db.blocks.push_back(b);
            }
        }
    }
    return true;
}

/* Entfernt abgelaufene Sperren. true, wenn etwas entfernt wurde (dann speichern). */
bool purge_expired(Database& db, long long now)
{
    const std::size_t before = db.blocks.size();
    std::vector<Block> kept;
    for (const Block& b : db.blocks) {
        if (b.expires > now) {
            kept.push_back(b);
        }
    }
    db.blocks = kept;
    return db.blocks.size() != before;
}

/* Schreibt in <db_path>.tmp und tauscht per rename() atomar aus. */
bool save(const std::string& db_path, const Database& db)
{
    const std::string tmp_path = db_path + ".tmp";
    {
        std::ofstream out(tmp_path, std::ios::trunc);
        if (!out) {
            return false;
        }
        for (const Failure& f : db.failures) {
            out << "F " << f.user << ' ' << f.ip << ' ' << f.count << '\n';
        }
        for (const Block& b : db.blocks) {
            out << "B " << b.ip << ' ' << b.expires << '\n';
        }
        out.flush();
        if (!out) {
            return false;
        }
    }

    std::error_code ec;
    fs::rename(tmp_path, db_path, ec);
    return !ec;
}

bool is_blocked_in(const Database& db, const std::string& ip)
{
    for (const Block& b : db.blocks) {
        if (b.ip == ip) {
            return true;
        }
    }
    return false;
}

long long now_seconds()
{
    return static_cast<long long>(std::time(nullptr));
}

} // namespace

/* ---------- oeffentliche Funktionen (siehe auth.h) ---------- */

int blacklist_seconds()
{
    const char* env = std::getenv("TW_BLACKLIST_SECONDS");
    if (env != nullptr) {
        char* end = nullptr;
        long value = std::strtol(env, &end, 10);
        if (end != env && *end == '\0' && value > 0 && value <= 86400) {
            return static_cast<int>(value);
        }
    }
    return DEFAULT_BLACKLIST_SECONDS;
}

bool blacklist_is_blocked(const std::string& db_path, const std::string& ip)
{
    if (!plausible_ip(ip)) {
        return false;
    }

    FileLock lock(db_path + ".lock");
    if (!lock.ok()) {
        return false;
    }

    Database db;
    if (!load(db_path, db)) {
        return false;
    }
    if (purge_expired(db, now_seconds())) {
        save(db_path, db);              // Aufraeumen; ein Fehler hier ist nicht schlimm
    }
    return is_blocked_in(db, ip);
}

int blacklist_register_failure(const std::string& db_path,
                               const std::string& user,
                               const std::string& ip)
{
    if (!is_valid_name(user) || !plausible_ip(ip)) {
        return -1;
    }

    FileLock lock(db_path + ".lock");
    if (!lock.ok()) {
        return -1;
    }

    Database db;
    if (!load(db_path, db)) {
        return -1;
    }
    const long long now = now_seconds();
    purge_expired(db, now);

    /* Zaehler fuer (user, ip) erhoehen oder neu anlegen. */
    int count = 0;
    std::size_t index = db.failures.size();
    for (std::size_t i = 0; i < db.failures.size(); ++i) {
        if (db.failures[i].user == user && db.failures[i].ip == ip) {
            index = i;
            break;
        }
    }
    if (index == db.failures.size()) {
        db.failures.push_back({user, ip, 1});
        count = 1;
    } else {
        count = ++db.failures[index].count;
    }

    /* Grenze erreicht: IP sperren, Zaehler fuer (user, ip) zuruecksetzen. */
    if (count >= MAX_LOGIN_ATTEMPTS) {
        if (!is_blocked_in(db, ip)) {
            db.blocks.push_back({ip, now + blacklist_seconds()});
        }
        db.failures.erase(db.failures.begin() + static_cast<std::ptrdiff_t>(index));
    }

    return save(db_path, db) ? count : -1;
}

void blacklist_reset(const std::string& db_path,
                     const std::string& user,
                     const std::string& ip)
{
    if (!is_valid_name(user) || !plausible_ip(ip)) {
        return;
    }

    FileLock lock(db_path + ".lock");
    if (!lock.ok()) {
        return;
    }

    Database db;
    if (!load(db_path, db)) {
        return;
    }
    purge_expired(db, now_seconds());

    std::vector<Failure> kept;
    for (const Failure& f : db.failures) {
        if (!(f.user == user && f.ip == ip)) {
            kept.push_back(f);
        }
    }
    db.failures = kept;
    save(db_path, db);
}
