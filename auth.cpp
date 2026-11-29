/*
 * auth.cpp - Pruefung von Username und Passwort gegen den LDAP-Server (TW-Mailer Pro)
 *
 * Ablauf ("Bind"): Wir versuchen, uns mit den Zugangsdaten des Users am LDAP-Server
 * anzumelden. Klappt das, sind Username und Passwort richtig.
 *
 * Uebersetzen: g++ ... auth.cpp -lldap -llber   (Ubuntu-Paket: libldap2-dev)
 */
#include "auth.h"
#include "common.h"

#include <ldap.h>
#include <sys/time.h>

#include <string>

namespace {

const char* const LDAP_URI         = "ldap://ldap.technikum-wien.at:389";
const char* const LDAP_USER_SUFFIX = "ou=people,dc=technikum-wien,dc=at";  // Base: dc=technikum-wien,dc=at

} // namespace

AuthResult ldap_check(const std::string& user, const std::string& password)
{
    /*
     * 1. Eingaben pruefen.
     * - Ungueltiger Username: Wuerde in den DN eingebaut, Zeichen wie ',' oder '=' waeren
     *   eine Einschleusung (LDAP-Injection).
     * - Leeres Passwort: LDAP behandelt das als "anonymer Bind", und der gelingt immer.
     */
    if (!is_valid_name(user) || password.empty()) {
        return AUTH_BAD_CREDENTIALS;
    }

    /* 2. Verbindung vorbereiten (noch kein Netzwerkverkehr). */
    LDAP* ld = nullptr;
    if (ldap_initialize(&ld, LDAP_URI) != LDAP_SUCCESS) {
        return AUTH_ERROR;
    }

    int version = LDAP_VERSION3;
    ldap_set_option(ld, LDAP_OPT_PROTOCOL_VERSION, &version);

    struct timeval timeout;                 // nach 5 s aufgeben, wenn der Server nicht antwortet
    timeout.tv_sec  = 5;
    timeout.tv_usec = 0;
    ldap_set_option(ld, LDAP_OPT_NETWORK_TIMEOUT, &timeout);

    /* 3. Verschluesseln (StartTLS) und anmelden. Ergebnis zunaechst "technischer Fehler". */
    AuthResult result = AUTH_ERROR;

    if (ldap_start_tls_s(ld, nullptr, nullptr) == LDAP_SUCCESS) {   // das Passwort geht nicht im Klartext ueber das Netz
        std::string dn = "uid=" + user + "," + LDAP_USER_SUFFIX;
        std::string pw = password;

        struct berval cred;                 // LDAP will das Passwort als Laenge + Zeiger
        cred.bv_val = &pw[0];
        cred.bv_len = pw.size();

        int rc = ldap_sasl_bind_s(ld, dn.c_str(), LDAP_SASL_SIMPLE, &cred,
                                  nullptr, nullptr, nullptr);

        if (rc == LDAP_SUCCESS) {
            result = AUTH_OK;
        } else if (rc == LDAP_INVALID_CREDENTIALS || rc == LDAP_NO_SUCH_OBJECT) {
            result = AUTH_BAD_CREDENTIALS;  // Passwort falsch oder User unbekannt
        }
        /* jeder andere Fehlercode bleibt AUTH_ERROR (Server meldet ein Problem) */
    }

    /* 4. Verbindung immer schliessen, egal wie es ausging. */
    ldap_unbind_ext_s(ld, nullptr, nullptr);
    return result;
}
