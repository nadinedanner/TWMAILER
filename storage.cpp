/*
 * storage.cpp - Speicherschicht fuer die Mails (TW-Mailer Pro)
 *
 * Aufbau im Spool-Verzeichnis:
 *   <spool>/.tmp/            Temp-Dateien fuer Nachrichten, die gerade empfangen werden
 *   <spool>/<user>/1.msg     eine Datei pro Nachricht (Name = ID)
 *   <spool>/<user>/.lock     Lock-Datei, nur zum Sperren
 *
 * Eine .msg-Datei besteht aus: Zeile 1 Sender, Zeile 2 Receiver, Zeile 3 Subject,
 * danach der Body.
 *
 * Synchronisation: Pro User gibt es einen flock() auf die Datei .lock.
 *   - Schreiben (store, delete): exklusiv (LOCK_EX), nur einer gleichzeitig
 *   - Lesen (list, read):        geteilt (LOCK_SH), mehrere gleichzeitig, aber nie
 *                                 gleichzeitig mit einem Schreiber
 * Das funktioniert zwischen Prozessen (fork) genauso wie zwischen Threads.
 *
 * Nachrichtennummer = Position in der sortierten Liste der IDs (ab 1). Die ID einer
 * neuen Nachricht ist die hoechste vorhandene ID + 1, deshalb stehen die
 * Nachrichten immer in der Reihenfolge, in der sie angekommen sind.
 *
 * Fehler im Dateisystem werfen bei std::filesystem eine Exception. Sie wird in jeder
 * oeffentlichen Funktion abgefangen und als IO_ERROR zurueckgegeben.
 */
#include "storage.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace fs = std::filesystem; // alias für filesystem namespace

namespace {

// sperrt Datei nicht mehrer Clients aufeinmal auf eine Datei zugreifen/verändern
class FileLock {
public:
    FileLock(const fs::path& path, int mode) //path: Pfad zur Datei / mode: LOCK_SH oder LOCK_EX

    {
        fd_ = ::open(path.c_str(), O_RDWR | O_CREAT, 0600); // fd_ = File Descriptor
        if (fd_ >= 0 && ::flock(fd_, mode) < 0) {   // falls datei geöffnet, 
            ::close(fd_);
            fd_ = -1;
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

/* IDs aller Nachrichten eines Users, die aelteste (kleinste ID) zuerst. */
std::vector<unsigned long long> sorted_ids(const fs::path& userdir)
{
    std::vector<unsigned long long> ids;

    for (const auto& entry : fs::directory_iterator(userdir)) {
        std::string stem = entry.path().stem().string();    // "12.msg" -> "12"

        bool is_message = entry.path().extension() == ".msg" &&
                          !stem.empty() && stem.size() <= 18 &&
                          stem.find_first_not_of("0123456789") == std::string::npos;
        if (is_message) {
            ids.push_back(std::stoull(stem));
        }
    }

    std::sort(ids.begin(), ids.end());
    return ids;
}

/* Liest eine Zeile Byte fuer Byte (so steht der Dateizeiger danach genau hinter dem '\n'). */
bool read_line_fd(int fd, std::string& line)
{
    line.clear();
    char c;
    while (::read(fd, &c, 1) == 1) {
        if (c == '\n') {
            return true;
        }
        line.push_back(c);
    }
    return false;                                           // Datei zu kurz
}

/*
 * Oeffnet eine Nachricht und liest Sender, Receiver und Subject.
 * Rueckgabe: offener File-Descriptor, der genau am Anfang des Bodys steht (bei Fehler -1).
 */
int open_message(const fs::path& file, std::string& sender, std::string& receiver,
                 std::string& subject)
{
    int fd = ::open(file.c_str(), O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    if (!read_line_fd(fd, sender) || !read_line_fd(fd, receiver) || !read_line_fd(fd, subject)) {
        ::close(fd);
        return -1;
    }
    return fd;
}

fs::path message_file(const fs::path& userdir, unsigned long long id)
{
    return userdir / (std::to_string(id) + ".msg");
}

} // namespace

/* ---------- oeffentliche Funktionen (siehe storage.h) ---------- */

Result begin_message(const std::string& spool_dir,
                     const std::string& sender,
                     const std::string& receiver,
                     const std::string& subject,
                     std::string& tmp_path,
                     int& fd)
{
    if (!is_valid_name(sender) || !is_valid_name(receiver)) {
        return INVALID;
    }
    if (subject.size() > MAX_SUBJECT || subject.find_first_of("\r\n") != std::string::npos) {
        return INVALID;
    }

    try {
        fs::path tmpdir = fs::path(spool_dir) / ".tmp";
        fs::create_directories(tmpdir);

        /* mkstemp legt eine neue Datei mit eindeutigem Namen an (XXXXXX wird ersetzt). */
        std::string name = (tmpdir / "msg-XXXXXX").string();
        int tmp_fd = ::mkstemp(&name[0]);
        if (tmp_fd < 0) {
            return IO_ERROR;
        }

        /* Die drei Kopfzeilen kommen sofort hinein, der Body wird vom Server angehaengt. */
        std::string header = sender + "\n" + receiver + "\n" + subject + "\n";
        if (::write(tmp_fd, header.data(), header.size()) != static_cast<ssize_t>(header.size())) {
            ::close(tmp_fd);
            ::unlink(name.c_str());
            return IO_ERROR;
        }

        tmp_path = name;
        fd = tmp_fd;
        return OK;
    } catch (const fs::filesystem_error&) {
        return IO_ERROR;
    }
}

Result store_message(const std::string& spool_dir,
                     const std::string& receiver,
                     const std::string& tmp_path)
{
    if (!is_valid_name(receiver)) {
        return INVALID;
    }
    /* Es duerfen nur Dateien aus <spool>/.tmp/ in den Spool verschoben werden. */
    fs::path tmp = tmp_path;
    if (tmp.parent_path() != fs::path(spool_dir) / ".tmp") {
        return INVALID;
    }

    try {
        fs::path userdir = fs::path(spool_dir) / receiver;
        fs::create_directories(userdir);

        /* Ab hier darf niemand sonst in diesem Postfach schreiben (sonst bekaemen
         * zwei Nachrichten dieselbe ID). */
        FileLock lock(userdir / ".lock", LOCK_EX);
        if (!lock.ok()) {
            return IO_ERROR;
        }

        std::vector<unsigned long long> ids = sorted_ids(userdir);
        unsigned long long new_id = ids.empty() ? 1 : ids.back() + 1;

        /* rename() im selben Dateisystem ist atomar: die Nachricht ist ganz oder gar nicht da. */
        fs::rename(tmp, message_file(userdir, new_id));
        return OK;
    } catch (const fs::filesystem_error&) {
        return IO_ERROR;
    }
}

void discard_message(const std::string& tmp_path)
{
    std::error_code ec;
    fs::remove(tmp_path, ec);               // Fehler egal: wir raeumen nur auf
}

Result list_messages(const std::string& spool_dir,
                     const std::string& user,
                     std::vector<std::string>& subjects)
{
    subjects.clear();
    if (!is_valid_name(user)) {
        return INVALID;
    }

    try {
        fs::path userdir = fs::path(spool_dir) / user;
        if (!fs::exists(userdir)) {
            return OK;                      // unbekannter User: 0 Nachrichten
        }

        FileLock lock(userdir / ".lock", LOCK_SH);
        if (!lock.ok()) {
            return IO_ERROR;
        }

        for (unsigned long long id : sorted_ids(userdir)) {
            std::string sender, receiver, subject;
            int fd = open_message(message_file(userdir, id), sender, receiver, subject);
            if (fd < 0) {
                subjects.clear();
                return IO_ERROR;
            }
            ::close(fd);                    // wir brauchen nur das Subject
            subjects.push_back(subject);
        }
        return OK;
    } catch (const fs::filesystem_error&) {
        return IO_ERROR;
    }
}

Result read_message(const std::string& spool_dir,
                    const std::string& user,
                    int number,
                    std::string& sender,
                    std::string& receiver,
                    std::string& subject,
                    int& body_fd)
{
    if (!is_valid_name(user) || number < 1) {
        return INVALID;
    }

    try {
        fs::path userdir = fs::path(spool_dir) / user;
        if (!fs::exists(userdir)) {
            return NOT_FOUND;
        }

        FileLock lock(userdir / ".lock", LOCK_SH);
        if (!lock.ok()) {
            return IO_ERROR;
        }

        std::vector<unsigned long long> ids = sorted_ids(userdir);
        if (static_cast<std::size_t>(number) > ids.size()) {
            return NOT_FOUND;
        }

        /*
         * Die Datei wird geoeffnet, solange wir die Sperre halten. Der offene
         * File-Descriptor bleibt auch nach einem DEL lesbar (die Datei verliert nur
         * ihren Namen), der Server kann also fertig senden.
         */
        int fd = open_message(message_file(userdir, ids[static_cast<std::size_t>(number) - 1]),
                              sender, receiver, subject);
        if (fd < 0) {
            return IO_ERROR;
        }
        body_fd = fd;
        return OK;
    } catch (const fs::filesystem_error&) {
        return IO_ERROR;
    }
}

Result delete_message(const std::string& spool_dir,
                      const std::string& user,
                      int number)
{
    if (!is_valid_name(user) || number < 1) {
        return INVALID;
    }

    try {
        fs::path userdir = fs::path(spool_dir) / user;
        if (!fs::exists(userdir)) {
            return NOT_FOUND;
        }

        FileLock lock(userdir / ".lock", LOCK_EX);
        if (!lock.ok()) {
            return IO_ERROR;
        }

        std::vector<unsigned long long> ids = sorted_ids(userdir);
        if (static_cast<std::size_t>(number) > ids.size()) {
            return NOT_FOUND;
        }

        fs::remove(message_file(userdir, ids[static_cast<std::size_t>(number) - 1]));
        return OK;
    } catch (const fs::filesystem_error&) {
        return IO_ERROR;
    }
}
