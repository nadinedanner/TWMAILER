/*
* stub_auth.cpp - Platzhalter fuer auth.cpp und blacklist.cpp
 *
 * Damit der Server schon gebaut und getestet werden kann, bevor LDAP und
 * Blacklist fertig sind. Wird nur fuer das Make-Ziel "server_stub" verwendet.
 *
 *   - Login klappt fuer jeden gueltigen Usernamen mit Passwort "test".
 *   - Die Blacklist sperrt nie, zaehlt aber Fehlversuche (nur im Speicher
 *     des jeweiligen Prozesses, also NICHT ueber Verbindungen hinweg).
 */

#include "auth.h"
#include "common.h"

AuthResult ldap_check(const std::string& user, const std::string& password)
{
    if (!is_valid_name(user) || password.empty()) {
        return AUTH_BAD_CREDENTIALS;
    }
    return (password == "test") ? AUTH_OK : AUTH_BAD_CREDENTIALS;
}

int blacklist_seconds()
{
    return DEFAULT_BLACKLIST_SECONDS;
}

bool blacklist_is_blocked(const std::string& /*db_path*/,
                          const std::string& /*ip*/)
{
    return false;   // Stub: niemand ist gesperrt
}

int blacklist_register_failure(const std::string& /*db_path*/,
                               const std::string& /*user*/,
                               const std::string& /*ip*/)
{
    static int count = 0;   // Stub: nur pro Prozess gezaehlt
    return ++count;
}

void blacklist_reset(const std::string& /*db_path*/,
                     const std::string& /*user*/,
                     const std::string& /*ip*/)
{
}