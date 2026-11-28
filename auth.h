/*
 * auth.h - Schnittstelle fuer LDAP-Login und Blacklist (TW-Mailer Pro)
 *
 * Teil 1: LDAP-Pruefung der Zugangsdaten (auth.cpp)
 * Teil 2: Fehlversuch-Zaehler und IP-Blacklist, persistent in einer Datei
 *         (blacklist.cpp). Jeder Zugriff auf die Datei laeuft unter
 *         flock(LOCK_EX), weil viele Server-Prozesse gleichzeitig zugreifen.
 *
 * Ablauf im Server bei LOGIN:
 *   1. blacklist_is_blocked(ip)           -> true: ERR, Verbindung schliessen
 *   2. ldap_check(user, password)
 *        AUTH_OK:                 blacklist_reset(), Session = eingeloggt, OK
 *        AUTH_BAD_CREDENTIALS:    blacklist_register_failure(), ERR
 *        AUTH_ERROR (LDAP weg):   ERR, aber KEIN Fehlversuch zaehlen
 *   3. Nach dem Fehlversuch: Ist der Zaehler bei MAX_LOGIN_ATTEMPTS,
 *      ist die IP bereits gesperrt -> Verbindung schliessen.
 */
#ifndef AUTH_H
#define AUTH_H

#include <string>

/* ---------- Konstanten ---------- */

constexpr int MAX_LOGIN_ATTEMPTS = 3;          // Fehlversuche pro (User, IP)
constexpr int DEFAULT_BLACKLIST_SECONDS = 60;  // Sperrdauer

/* ---------- LDAP ---------- */

enum AuthResult {
    AUTH_OK,                // Zugangsdaten stimmen
    AUTH_BAD_CREDENTIALS,   // User unbekannt oder Passwort falsch
    AUTH_ERROR              // technischer Fehler (LDAP nicht erreichbar o.ae.)
};

/*
 * Prueft user/password gegen den LDAP-Server
 * (ldap.technikum-wien.at:389, Base dc=technikum-wien,dc=at).
 * Ablauf: Search nach (uid=<user>), dann Bind mit dem gefundenen DN.
 * user wird vorher mit is_valid_name() geprueft (Schutz vor Filter-Injection);
 * ist er ungueltig, kommt AUTH_BAD_CREDENTIALS zurueck.
 * Ein leeres Passwort ist immer AUTH_BAD_CREDENTIALS
 * (sonst waere es ein anonymer Bind, der "gelingt").
 */
AuthResult ldap_check(const std::string& user, const std::string& password);

/* ---------- Blacklist ---------- */

/*
 * Sperrdauer in Sekunden: Umgebungsvariable TW_BLACKLIST_SECONDS, falls
 * gesetzt und gueltig, sonst DEFAULT_BLACKLIST_SECONDS.
 * (Zum Testen kann man so 5 s statt 60 s einstellen.)
 */
int blacklist_seconds();

/*
 * true, wenn die IP aktuell gesperrt ist. Abgelaufene Eintraege werden
 * dabei aus der Datei entfernt.
 * Bei einem Dateifehler: false (der Login-Versuch wird dann nicht
 * pauschal verhindert, LDAP prueft trotzdem).
 */
bool blacklist_is_blocked(const std::string& db_path, const std::string& ip);

/*
 * Zaehlt einen Fehlversuch fuer (user, ip) und liefert den neuen Stand (1, 2, 3).
 * Erreicht der Zaehler MAX_LOGIN_ATTEMPTS, wird die IP fuer
 * blacklist_seconds() gesperrt und der Zaehler zurueckgesetzt.
 * Rueckgabe -1 bei Dateifehler.
 */
int blacklist_register_failure(const std::string& db_path,
                               const std::string& user,
                               const std::string& ip);

/* Nach erfolgreichem Login: Fehlversuche von (user, ip) loeschen. */
void blacklist_reset(const std::string& db_path,
                     const std::string& user,
                     const std::string& ip);

/*
 * Dateiformat db_path, eine Zeile pro Eintrag:
 *   F <user> <ip> <anzahl>              Fehlversuche
 *   B <ip> <ablauf-in-unixzeit>         Sperre
 */

#endif /* AUTH_H */
