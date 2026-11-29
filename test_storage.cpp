/*
 * test_storage.cpp - Tests fuer storage.cpp (ohne Netzwerk)
 *
 * Aufruf:
 *   ./test_storage                                       alle Tests laufen lassen
 *   ./test_storage send <spool> <sender> <empfaenger> <betreff>
 *                                                        eine Nachricht ablegen
 *                                                        (wird von test_parallel.sh benutzt)
 */
#include "storage.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;

/* ---------- Mini-Testgeruest ---------- */

static int failures = 0;

/* Wenn die Bedingung falsch ist: Fehler mit Zeilennummer ausgeben und mitzaehlen. */
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::cout << "  FEHLER (Zeile " << __LINE__ << "): " #cond "\n"; \
            failures++;                                                      \
        }                                                                    \
    } while (0)

/* ---------- Hilfsfunktionen ---------- */

/* Legt ein leeres, neues Spool-Verzeichnis an. */
static std::string make_spool()
{
    char name[] = "/tmp/twmailer-test-XXXXXX";
    mkdtemp(name);
    return name;
}

/* Legt eine Nachricht ab, so wie es der Server tun wird: begin -> Body schreiben -> store. */
static Result send_message(const std::string& spool, const std::string& sender,
                           const std::string& receiver, const std::string& subject,
                           const std::string& body)
{
    std::string tmp_path;
    int fd = -1;

    Result r = begin_message(spool, sender, receiver, subject, tmp_path, fd);
    if (r != OK) {
        return r;
    }

    ssize_t written = write(fd, body.data(), body.size());
    close(fd);
    if (written != static_cast<ssize_t>(body.size())) {
        discard_message(tmp_path);
        return IO_ERROR;
    }

    r = store_message(spool, receiver, tmp_path);
    if (r != OK) {
        discard_message(tmp_path);
    }
    return r;
}

/* Liest einen File-Descriptor bis zum Ende und schliesst ihn. */
static std::string read_all(int fd)
{
    std::string result;
    char buf[4096];
    ssize_t n;

    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        result.append(buf, static_cast<std::size_t>(n));
    }
    close(fd);
    return result;
}

/* Gibt die Zahl der Eintraege in einem Verzeichnis zurueck (0, wenn es fehlt). */
static int count_entries(const fs::path& dir)
{
    std::error_code ec;
    int count = 0;
    for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        count++;
    }
    return count;
}

/* ---------- Tests ---------- */

/* Normaler Ablauf: senden, auflisten, lesen, loeschen. */
static void test_basic()
{
    std::cout << "test_basic\n";
    std::string spool = make_spool();

    CHECK(send_message(spool, "alice", "bob", "Betreff 1", "Text 1\n") == OK);
    CHECK(send_message(spool, "alice", "bob", "Betreff 2", "Zeile A\nZeile B\n") == OK);
    CHECK(send_message(spool, "carol", "bob", "Betreff 3", "Text 3\n") == OK);

    /* LIST: alle drei, aelteste zuerst */
    std::vector<std::string> subjects;
    CHECK(list_messages(spool, "bob", subjects) == OK);
    CHECK(subjects.size() == 3);
    if (subjects.size() == 3) {
        CHECK(subjects[0] == "Betreff 1");
        CHECK(subjects[1] == "Betreff 2");
        CHECK(subjects[2] == "Betreff 3");
    }

    /* READ Nummer 2: Sender, Receiver, Subject und Body stimmen */
    std::string sender, receiver, subject;
    int fd = -1;
    CHECK(read_message(spool, "bob", 2, sender, receiver, subject, fd) == OK);
    CHECK(sender == "alice");
    CHECK(receiver == "bob");
    CHECK(subject == "Betreff 2");
    CHECK(read_all(fd) == "Zeile A\nZeile B\n");

    /* DEL Nummer 1: die Nummern ruecken nach */
    CHECK(delete_message(spool, "bob", 1) == OK);
    CHECK(list_messages(spool, "bob", subjects) == OK);
    CHECK(subjects.size() == 2);
    if (subjects.size() == 2) {
        CHECK(subjects[0] == "Betreff 2");
    }

    /* Neue ID = hoechste vorhandene + 1: die neue Nachricht bekommt 4.msg, nicht 1.msg */
    CHECK(send_message(spool, "alice", "bob", "Betreff 4", "Text 4\n") == OK);
    CHECK(fs::exists(fs::path(spool) / "bob" / "4.msg"));
    CHECK(!fs::exists(fs::path(spool) / "bob" / "1.msg"));

    fs::remove_all(spool);
}

/* Fehlerfaelle: ungueltige Eingaben und nicht vorhandene Nachrichten. */
static void test_errors()
{
    std::cout << "test_errors\n";
    std::string spool = make_spool();
    std::vector<std::string> subjects;
    std::string sender, receiver, subject;
    int fd = -1;

    /* Unbekannter User: LIST liefert 0 Nachrichten, kein Fehler */
    CHECK(list_messages(spool, "niemand", subjects) == OK);
    CHECK(subjects.empty());

    /* Ungueltiger Username (Path Traversal) */
    CHECK(list_messages(spool, "../x", subjects) == INVALID);

    /* Ungueltige Nummer / nicht vorhanden */
    CHECK(send_message(spool, "alice", "bob", "Hallo", "Text\n") == OK);
    CHECK(read_message(spool, "bob", 0, sender, receiver, subject, fd) == INVALID);
    CHECK(read_message(spool, "bob", 999, sender, receiver, subject, fd) == NOT_FOUND);
    CHECK(delete_message(spool, "bob", 0) == INVALID);
    CHECK(delete_message(spool, "bob", 999) == NOT_FOUND);
    CHECK(read_message(spool, "niemand", 1, sender, receiver, subject, fd) == NOT_FOUND);

    /* Subject: 80 Zeichen sind erlaubt, 81 nicht, Zeilenumbruch auch nicht */
    CHECK(send_message(spool, "alice", "bob", std::string(80, 'x'), "Text\n") == OK);
    CHECK(send_message(spool, "alice", "bob", std::string(81, 'x'), "Text\n") == INVALID);
    CHECK(send_message(spool, "alice", "bob", "zwei\nZeilen", "Text\n") == INVALID);

    /* Ungueltige Namen bei Sender und Empfaenger */
    CHECK(send_message(spool, "alice", "a/b", "Hallo", "Text\n") == INVALID);
    CHECK(send_message(spool, "alice", "..", "Hallo", "Text\n") == INVALID);
    CHECK(send_message(spool, "", "bob", "Hallo", "Text\n") == INVALID);

    fs::remove_all(spool);
}

/* Abbruch beim Senden: discard_message raeumt auf, nichts bleibt zurueck. */
static void test_discard()
{
    std::cout << "test_discard\n";
    std::string spool = make_spool();

    std::string tmp_path;
    int fd = -1;
    CHECK(begin_message(spool, "alice", "bob", "Hallo", tmp_path, fd) == OK);
    CHECK(fs::exists(tmp_path));            // Temp-Datei existiert waehrend des Empfangs
    close(fd);

    discard_message(tmp_path);              // Verbindung abgebrochen
    CHECK(!fs::exists(tmp_path));
    CHECK(count_entries(fs::path(spool) / ".tmp") == 0);

    std::vector<std::string> subjects;
    CHECK(list_messages(spool, "bob", subjects) == OK);
    CHECK(subjects.empty());                // keine halbe Nachricht im Spool

    fs::remove_all(spool);
}

/* Eine Nachricht ohne Text ist erlaubt. */
static void test_empty_body()
{
    std::cout << "test_empty_body\n";
    std::string spool = make_spool();

    CHECK(send_message(spool, "alice", "bob", "Leer", "") == OK);

    std::string sender, receiver, subject;
    int fd = -1;
    CHECK(read_message(spool, "bob", 1, sender, receiver, subject, fd) == OK);
    CHECK(read_all(fd) == "");

    fs::remove_all(spool);
}

/* Eine Nachricht wird geloescht, waehrend sie gerade gelesen wird: Lesen klappt trotzdem. */
static void test_delete_while_reading()
{
    std::cout << "test_delete_while_reading\n";
    std::string spool = make_spool();
    std::string body(1000, 'x');

    CHECK(send_message(spool, "alice", "bob", "Hallo", body) == OK);

    std::string sender, receiver, subject;
    int fd = -1;
    CHECK(read_message(spool, "bob", 1, sender, receiver, subject, fd) == OK);

    char buf[10];
    CHECK(read(fd, buf, sizeof(buf)) == 10);          // Server hat angefangen zu lesen ...
    CHECK(delete_message(spool, "bob", 1) == OK);     // ... ein anderer Client loescht ...
    CHECK(read_all(fd).size() == 990);                // ... der Rest ist trotzdem noch da

    fs::remove_all(spool);
}

/* Grosse Nachricht (5 MB) kommt vollstaendig an. */
static void test_large_body()
{
    std::cout << "test_large_body\n";
    std::string spool = make_spool();
    std::string body(5 * 1024 * 1024, 'a');

    CHECK(send_message(spool, "alice", "bob", "Gross", body) == OK);

    std::string sender, receiver, subject;
    int fd = -1;
    CHECK(read_message(spool, "bob", 1, sender, receiver, subject, fd) == OK);
    CHECK(read_all(fd) == body);

    fs::remove_all(spool);
}

/* ---------- main ---------- */

int main(int argc, char* argv[])
{
    /* Modus "send": nur eine Nachricht ablegen (fuer test_parallel.sh) */
    if (argc == 6 && std::string(argv[1]) == "send") {
        Result r = send_message(argv[2], argv[3], argv[4], argv[5], "Testnachricht\n");
        return r == OK ? 0 : 1;
    }

    test_basic();
    test_errors();
    test_discard();
    test_empty_body();
    test_delete_while_reading();
    test_large_body();

    if (failures == 0) {
        std::cout << "\nAlle Tests bestanden.\n";
        return 0;
    }
    std::cout << "\n" << failures << " Fehler.\n";
    return 1;
}
