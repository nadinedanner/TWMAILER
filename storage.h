/*
 * storage.h - Schnittstelle der Speicherschicht (TW-Mailer Pro)
 *
 * Der Server ruft nur diese Funktionen auf. Alles Wissen ueber Dateilayout,
 * Dateiformat und Locking steckt in storage.cpp.
 *
 * Layout im Spool-Verzeichnis:
 *   <spool>/<user>/<id>.msg   eine Datei pro Nachricht
 *   <spool>/<user>/.lock      Lock-Datei (flock) pro User
 *   <spool>/<user>/.nextid    naechste freie ID
 *   <spool>/tmp/              Temp-Dateien fuer Nachrichten, die gerade empfangen werden
 *
 * Dateiformat einer .msg-Datei:
 *   Zeile 1: Sender, Zeile 2: Receiver, Zeile 3: Subject, danach der Body
 *   (ohne den Schlusspunkt; den haengt der Server bei READ selbst an).
 *
 * Nachrichtennummern: 1-basiert, Reihenfolge = Reihenfolge von list_messages()
 * (aelteste zuerst). Nach einem delete_message() ruecken die Nummern nach.
 * Intern gibt es feste IDs, die nie wiederverwendet werden.
 *
 * Alle Funktionen pruefen Usernamen selbst mit is_valid_name() (Schutz vor
 * Path Traversal), auch wenn der Server das schon getan hat.
 * Locking: flock() pro User; Schreiben (store, delete) exklusiv, Lesen (list, read) geteilt.
 */
#ifndef STORAGE_H
#define STORAGE_H

#include <string>
#include <vector>

#include "common.h"

/*
 * Schritt 1 beim Empfangen einer Nachricht (SEND):
 * Legt in <spool>/tmp/ eine Temp-Datei an und schreibt bereits Sender,
 * Receiver und Subject (je eine Zeile) hinein.
 *
 *   tmp_path: wird gesetzt (Pfad der Temp-Datei)
 *   fd:       offener File-Descriptor, Schreibposition steht hinter den 3 Zeilen.
 *             Der Server haengt den Body direkt an (write) und schliesst den fd.
 *
 * INVALID, wenn sender/receiver ungueltig sind, das Subject laenger als
 * MAX_SUBJECT ist oder ein '\n' enthaelt.
 */
Result begin_message(const std::string& spool_dir,
                     const std::string& sender,
                     const std::string& receiver,
                     const std::string& subject,
                     std::string& tmp_path,
                     int& fd);

/*
 * Schritt 2 (Body vollstaendig empfangen): verschiebt die Temp-Datei per
 * rename() in die Inbox von receiver und vergibt dabei die ID.
 * rename() im selben Dateisystem ist atomar: Es gibt nie halbe Nachrichten im Spool.
 * Legt das User-Verzeichnis an, falls es noch nicht existiert.
 */
Result store_message(const std::string& spool_dir,
                     const std::string& receiver,
                     const std::string& tmp_path);

/*
 * Statt Schritt 2: Empfang abgebrochen (Verbindung weg, Fehler).
 * Loescht die Temp-Datei. Fehler werden ignoriert.
 */
void discard_message(const std::string& tmp_path);

/*
 * Liefert die Betreffs aller Nachrichten von user (aelteste zuerst).
 * Unbekannter User oder keine Nachrichten: OK mit leerem Vektor.
 * Die Anzahl ist subjects.size().
 */
Result list_messages(const std::string& spool_dir,
                     const std::string& user,
                     std::vector<std::string>& subjects);

/*
 * Liest Nachricht Nr. number (1-basiert) von user.
 *   sender, receiver, subject: werden gesetzt.
 *   body_fd: offener File-Descriptor, Leseposition am Anfang des Bodys.
 *            Der Aufrufer liest bis EOF (z.B. in 64-KiB-Bloecken, ohne die
 *            ganze Nachricht in den RAM zu laden) und schliesst ihn.
 *            Ein geoeffneter fd bleibt auch lesbar, wenn die Nachricht
 *            inzwischen per DEL geloescht wird.
 *
 * INVALID:   number < 1 oder ungueltiger Username
 * NOT_FOUND: Nachricht existiert nicht
 */
Result read_message(const std::string& spool_dir,
                    const std::string& user,
                    int number,
                    std::string& sender,
                    std::string& receiver,
                    std::string& subject,
                    int& body_fd);

/*
 * Loescht Nachricht Nr. number (1-basiert) von user.
 * INVALID:   number < 1 oder ungueltiger Username
 * NOT_FOUND: Nachricht existiert nicht
 */
Result delete_message(const std::string& spool_dir,
                      const std::string& user,
                      int number);

#endif /* STORAGE_H */