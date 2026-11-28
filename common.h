/*
 *   - Konstanten
 *   - enum Result        (Rueckgabewerte der Storage-Schicht)
 *   - enum ReadResult    (Rueckgabewerte beim Zeilenlesen)
 *   - LineReader         (gepufferter Zeilenleser fuer Sockets und stdin)
 *   - send_all()         (sendet garantiert alle Bytes)
 *   - is_valid_name()    (Validierung von Usernamen und Empfaengern)
 */

#ifndef COMMON_H
#define COMMON_H

#include <cstddef>
#include <string>

/* ---------- Konstanten ---------- */

constexpr std::size_t MAX_LINE      = 4096;      // max. Laenge einer Kommandozeile
constexpr std::size_t MAX_BODY_LINE = 1u << 20;  // max. Laenge einer Body-Zeile (1 MiB)
constexpr std::size_t MAX_NAME_LEN  = 32;        // max. Laenge von Username/Receiver
constexpr std::size_t MAX_SUBJECT   = 80;        // max. Laenge des Betreffs

/* ---------- Rueckgabewerte ---------- */

/* Ergebnis von Storage-Funktionen (und anderen Operationen, die scheitern koennen) */
enum Result {
    OK,         // Operation erfolgreich
    NOT_FOUND,  // User oder Nachricht existiert nicht
    INVALID,    // ungueltige Eingabe (z.B. ungueltiger Name, Nummer < 1)
    IO_ERROR    // Fehler im Dateisystem / Systemaufruf
};

/* Ergebnis von LineReader::read_line() */
enum ReadResult {
    READLINE_OK       = 1,   // Zeile wurde gelesen
    READLINE_EOF      = 0,   // Gegenseite hat Verbindung geschlossen
    READLINE_ERROR    = -1,  // Lesefehler (errno ist gesetzt)
    READLINE_TOO_LONG = -2   // Zeile war laenger als erlaubt, Rest wurde verworfen
};

/* ---------- Zeilenleser ---------- */

/*
 * Liest Zeilen aus einem File-Descriptor (Socket oder stdin).
 *
 * Intern wird in Bloecken gelesen (ein read() holt bis zu 8 KiB), damit auch
 * grosse Nachrichten nicht Byte fuer Byte ueber Systemaufrufe laufen.
 *
 * WICHTIG: Pro Verbindung gibt es genau EIN LineReader-Objekt, und alles wird
 * ueber dieses Objekt gelesen. Wuerde man zusaetzlich direkt read() auf den
 * File-Descriptor aufrufen, gingen die bereits gepufferten Bytes verloren.
 */
class LineReader {
public:
    explicit LineReader(int fd);

    // Kopieren verbieten: zwei Objekte mit demselben Puffer-Zustand waeren ein Fehler.
    LineReader(const LineReader&) = delete;
    LineReader& operator=(const LineReader&) = delete;

    /*
     * Liest eine Zeile (bis '\n') in line. '\n' und ein davorstehendes '\r'
     * werden entfernt.
     *   max_len: maximale Zeilenlaenge ohne Zeilenende, 0 = unbegrenzt.
     *
     * READLINE_EOF:       auch wenn die Verbindung mitten in einer Zeile endet
     *                     (ohne '\n'). Eine solche unvollstaendige Zeile wird
     *                     verworfen, damit ein Abbruch nie als gueltiges
     *                     Nachrichtenende gewertet wird.
     * READLINE_TOO_LONG:  die ganze Zeile wurde gelesen, aber verworfen
     *                     (line ist dann leer).
     */
    ReadResult read_line(std::string& line, std::size_t max_len = MAX_LINE);

private:
    static constexpr std::size_t BUF_SIZE = 8192;

    int         fd_;
    char        buf_[BUF_SIZE];
    std::size_t pos_ = 0;  // naechstes ungelesenes Byte in buf_
    std::size_t len_ = 0;  // Anzahl gueltiger Bytes in buf_
};

/* ---------- Senden ---------- */

/*
 * Sendet genau len Bytes ueber einen Socket (send() in einer Schleife, weil
 * send() auch weniger Bytes als verlangt senden darf).
 * Rueckgabe: true = alles gesendet, false = Fehler (z.B. Verbindung weg).
 * Kein SIGPIPE: eine geschlossene Verbindung liefert nur false.
 */
bool send_all(int fd, const char* data, std::size_t len);

/* Komfort-Variante fuer std::string. */
bool send_all(int fd, const std::string& str);

/* ---------- Validierung ---------- */

/*
 * true, wenn name 1..MAX_NAME_LEN Zeichen lang ist und nur aus
 * A-Z, a-z, 0-9, '_' und '-' besteht.
 * Sperrt damit auch '.', '/' und '\0' -> kein Path Traversal ("../x").
 * Wird fuer Usernames UND Empfaenger verwendet.
 */
bool is_valid_name(const std::string& name);

#endif /* COMMON_H */
