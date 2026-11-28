#include "common.h"

#include <cerrno>

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

/* ---------- LineReader ---------- */

LineReader::LineReader(int fd) : fd_(fd) {}

ReadResult LineReader::read_line(std::string& line, std::size_t max_len)
{
    line.clear();
    bool too_long = false;

    for (;;) {
        // Puffer leer? Dann den naechsten Block vom File-Descriptor holen.
        if (pos_ == len_) {
            ssize_t n = ::read(fd_, buf_, BUF_SIZE);

            if (n < 0) {
                if (errno == EINTR) {   // von Signal unterbrochen -> nochmal versuchen
                    continue;
                }
                return READLINE_ERROR;
            }
            if (n == 0) {               // Gegenseite hat geschlossen
                line.clear();           // unvollstaendige Zeile verwerfen
                return READLINE_EOF;
            }
            pos_ = 0;
            len_ = static_cast<std::size_t>(n);
        }

        // Ein Zeichen aus dem Puffer verarbeiten.
        char c = buf_[pos_++];

        if (c == '\n') {
            break;                      // Zeilenende erreicht
        }
        if (max_len != 0 && line.size() >= max_len) {
            too_long = true;            // Rest der Zeile lesen, aber verwerfen
        } else {
            line.push_back(c);
        }
    }

    if (too_long) {
        line.clear();
        return READLINE_TOO_LONG;
    }

    // Windows/telnet-Zeilenende "\r\n": das '\r' entfernen.
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return READLINE_OK;
}

/* ---------- Senden ---------- */

bool send_all(int fd, const char* data, std::size_t len)
{
    std::size_t total = 0;

    while (total < len) {
        // MSG_NOSIGNAL: kein SIGPIPE, wenn die Gegenseite schon weg ist.
        ssize_t n = ::send(fd, data + total, len - total, MSG_NOSIGNAL);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        total += static_cast<std::size_t>(n);
    }
    return true;
}

bool send_all(int fd, const std::string& str)
{
    return send_all(fd, str.data(), str.size());
}

/* ---------- Validierung ---------- */

bool is_valid_name(const std::string& name)
{
    if (name.empty() || name.size() > MAX_NAME_LEN) {
        return false;
    }
    for (char c : name) {
        bool ok = (c >= 'a' && c <= 'z') ||
                  (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') ||
                  c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}
