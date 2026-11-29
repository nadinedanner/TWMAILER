/*
 * test_auth.cpp - Tests fuer auth.cpp (LDAP) und blacklist.cpp (ohne Netzwerk)
 *
 * Aufruf:
 *   ./test_auth                      automatische Tests (dauert ca. 4 Sekunden)
 *   ./test_auth <user> <passwort>    echter LDAP-Login (nur im Technikum-Netz oder per VPN)
 */
#include "auth.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include <unistd.h>

static int failures = 0;

/* Wenn die Bedingung falsch ist: Fehler mit Zeilennummer ausgeben und mitzaehlen. */
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::cout << "  FEHLER (Zeile " << __LINE__ << "): " #cond "\n"; \
            failures++;                                                      \
        }                                                                    \
    } while (0)

/* Ungueltige Eingaben werden abgelehnt, ohne dass ein LDAP-Server noetig ist. */
static void test_ldap_inputs()
{
    std::cout << "test_ldap_inputs\n";

    CHECK(ldap_check("alice", "") == AUTH_BAD_CREDENTIALS);                  // leeres Passwort
    CHECK(ldap_check("", "geheim") == AUTH_BAD_CREDENTIALS);                 // leerer Username
    CHECK(ldap_check("a,ou=x", "geheim") == AUTH_BAD_CREDENTIALS);           // Zeichen fuer Injection
    CHECK(ldap_check("../x", "geheim") == AUTH_BAD_CREDENTIALS);
}

/* 3 Fehlversuche -> Sperre, Ablauf nach der Sperrzeit, Reset, Speicherung in der Datei. */
static void test_blacklist()
{
    std::cout << "test_blacklist\n";

    setenv("TW_BLACKLIST_SECONDS", "3", 1);            // 3 s statt 60 s, damit der Test schnell ist
    CHECK(blacklist_seconds() == 3);

    char dir[] = "/tmp/twmailer-auth-XXXXXX";
    mkdtemp(dir);
    std::string db = std::string(dir) + "/blacklist.db";
    std::string ip = "10.0.0.1";

    CHECK(!blacklist_is_blocked(db, ip));              // am Anfang nicht gesperrt

    CHECK(blacklist_register_failure(db, "alice", ip) == 1);
    CHECK(blacklist_register_failure(db, "alice", ip) == 2);
    CHECK(blacklist_register_failure(db, "bob", ip) == 1);   // anderer User: eigener Zaehler
    CHECK(!blacklist_is_blocked(db, ip));              // noch kein User bei 3

    CHECK(blacklist_register_failure(db, "alice", ip) == 3);
    CHECK(blacklist_is_blocked(db, ip));               // 3. Fehlversuch: IP gesperrt
    CHECK(!blacklist_is_blocked(db, "10.0.0.2"));      // andere IP nicht betroffen

    /* Persistenz: Die Sperre steht in der Datei (ueberlebt also einen Neustart). */
    std::ifstream file(db);
    std::stringstream content;
    content << file.rdbuf();
    CHECK(content.str().find("B 10.0.0.1 ") != std::string::npos);

    /* Reset: Nach erfolgreichem Login beginnt der Zaehler wieder bei 1. */
    blacklist_register_failure(db, "carol", "10.0.0.3");
    blacklist_reset(db, "carol", "10.0.0.3");
    CHECK(blacklist_register_failure(db, "carol", "10.0.0.3") == 1);

    /* Nach der Sperrzeit ist die IP wieder frei. */
    sleep(4);
    CHECK(!blacklist_is_blocked(db, ip));

    std::filesystem::remove_all(dir);
}

int main(int argc, char* argv[])
{
    /* Echter Login: ./test_auth <user> <passwort> */
    if (argc == 3) {
        AuthResult r = ldap_check(argv[1], argv[2]);
        if (r == AUTH_OK) {
            std::cout << "AUTH_OK: Login erfolgreich\n";
        } else if (r == AUTH_BAD_CREDENTIALS) {
            std::cout << "AUTH_BAD_CREDENTIALS: User oder Passwort falsch\n";
        } else {
            std::cout << "AUTH_ERROR: LDAP-Server nicht erreichbar oder Fehler\n";
        }
        return 0;
    }

    test_ldap_inputs();
    test_blacklist();

    if (failures == 0) {
        std::cout << "\nAlle Tests bestanden.\n";
        return 0;
    }
    std::cout << "\n" << failures << " Fehler.\n";
    return 1;
}
