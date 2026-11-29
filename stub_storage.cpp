/*
 * stub_storage.cpp - Platzhalter fuer storage.cpp (Person B)
 *
 * Damit der Server schon gebaut und getestet werden kann, bevor das echte
 * Storage fertig ist. Wird nur fuer das Make-Ziel "server_stub" verwendet.
 *
 *   - Jedes Postfach enthaelt immer dieselben 2 Fake-Nachrichten.
 *   - SEND funktioniert (Body wird in eine Temp-Datei geschrieben),
 *     die Nachricht wird danach aber verworfen und taucht in LIST nicht auf.
 *   - DEL meldet OK, loescht aber nichts.
 */

#include "storage.h"

#include <cstdlib>
#include <unistd.h>

static const std::vector<std::string> FAKE_SUBJECTS = { "Willkommen", "Testnachricht" };

Result begin_message(const std::string&, const std::string& sender,
                     const std::string& receiver, const std::string& subject,
                     std::string& tmp_path, int& fd)
{
    if (!is_valid_name(sender) || !is_valid_name(receiver) ||
        subject.size() > MAX_SUBJECT) {
        return INVALID;
    }
    char name[] = "/tmp/twmailer-stub-XXXXXX";
    fd = mkstemp(name);
    if (fd < 0) return IO_ERROR;
    tmp_path = name;
    return OK;
}

Result store_message(const std::string&, const std::string&, const std::string& tmp_path)
{
    unlink(tmp_path.c_str());       // Stub: nicht wirklich speichern
    return OK;
}

void discard_message(const std::string& tmp_path)
{
    unlink(tmp_path.c_str());
}

Result list_messages(const std::string&, const std::string& user,
                     std::vector<std::string>& subjects)
{
    if (!is_valid_name(user)) return INVALID;
    subjects = FAKE_SUBJECTS;
    return OK;
}

Result read_message(const std::string&, const std::string& user, int number,
                    std::string& sender, std::string& receiver,
                    std::string& subject, int& body_fd)
{
    if (!is_valid_name(user) || number < 1) return INVALID;
    if (number > static_cast<int>(FAKE_SUBJECTS.size())) return NOT_FOUND;

    sender = "stub";
    receiver = user;
    subject = FAKE_SUBJECTS[number - 1];

    // Body in eine Temp-Datei schreiben und den fd an den Anfang setzen.
    char name[] = "/tmp/twmailer-stub-XXXXXX";
    body_fd = mkstemp(name);
    if (body_fd < 0) return IO_ERROR;
    unlink(name);                   // Datei verschwindet, sobald fd geschlossen wird
    std::string body = "Das ist Fake-Nachricht Nr. " + std::to_string(number) + ".\n";
    if (write(body_fd, body.data(), body.size()) < 0 || lseek(body_fd, 0, SEEK_SET) < 0) {
        close(body_fd);
        return IO_ERROR;
    }
    return OK;
}

Result delete_message(const std::string&, const std::string& user, int number)
{
    if (!is_valid_name(user) || number < 1) return INVALID;
    if (number > static_cast<int>(FAKE_SUBJECTS.size())) return NOT_FOUND;
    return OK;                      // Stub: nicht wirklich loeschen
}