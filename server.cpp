#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "auth.h"
#include "common.h"
#include "storage.h"

/* Zustand einer Verbindung (lebt nur im Kind-Prozess).
 * Fehlversuche stehen NICHT hier, sondern in der Blacklist-Datei,
 * sonst wuerde jeder neue Connect den Zaehler zuruecksetzen. */
struct Session {
    int fd;
    std::string ip;
    std::string spool;
    std::string blacklist;
    bool logged_in = false;
    std::string user;
};

/* SIGCHLD: beendete Kinder abholen, sonst bleiben Zombies.
 * Schleife, weil mehrere Kinder gleichzeitig enden koennen. */
static void on_sigchld(int)
{
    int saved = errno;
    while (waitpid(-1, nullptr, WNOHANG) > 0) {}
    errno = saved;
}

static bool reply(const Session& s, bool ok)
{
    return send_all(s.fd, ok ? "OK\n" : "ERR\n");
}

/* Liest eine Argumentzeile. false = Verbindung weg. */
static bool read_arg(LineReader& in, std::string& arg)
{
    ReadResult r = in.read_line(arg);
    if (r == READLINE_TOO_LONG) arg.clear();   // leer = ungueltig -> ERR
    return r == READLINE_OK || r == READLINE_TOO_LONG;
}

/* "3" -> 3, alles andere (auch "abc", "-1") -> 0 (Storage lehnt 0 ab) */
static int to_number(const std::string& text)
{
    if (text.empty() || text.size() > 9) return 0;
    for (char c : text) {
        if (c < '0' || c > '9') return 0;
    }
    return std::stoi(text);
}

/*
 * Alle Handler lesen ZUERST alle Zeilen ihres Kommandos und pruefen DANN
 * den Login. Sonst wuerden uebrige Zeilen als neue Kommandos gelesen.
 * Rueckgabe: true = weiter, false = Verbindung beenden.
 */

static bool do_login(Session& s, LineReader& in)
{
    std::string user, pw;
    if (!read_arg(in, user) || !read_arg(in, pw)) return false;
    if (s.logged_in) return reply(s, false);

    if (blacklist_is_blocked(s.blacklist, s.ip)) {
        reply(s, false);
        return false;                               // gesperrt -> trennen
    }

    AuthResult r = ldap_check(user, pw);
    if (r == AUTH_OK) {
        blacklist_reset(s.blacklist, user, s.ip);
        s.logged_in = true;
        s.user = user;
        return reply(s, true);
    }
    if (r == AUTH_BAD_CREDENTIALS) {
        int count = blacklist_register_failure(s.blacklist, user, s.ip);
        reply(s, false);
        return count < MAX_LOGIN_ATTEMPTS;          // 3. Fehlversuch -> trennen
    }
    return reply(s, false);                         // LDAP weg: zaehlt nicht
}

/* Body wird zeilenweise direkt in die Temp-Datei geschrieben:
 * Es liegt nie die ganze Nachricht im RAM. */
static bool do_send(Session& s, LineReader& in)
{
    std::string to, subject, line, tmp;
    if (!read_arg(in, to) || !read_arg(in, subject)) return false;

    int fd = -1;
    FILE* file = nullptr;
    if (s.logged_in && begin_message(s.spool, s.user, to, subject, tmp, fd) == OK) {
        file = fdopen(fd, "w");                     // gepuffertes Schreiben
        if (!file) { close(fd); discard_message(tmp); }
    }
    bool ok = (file != nullptr);

    // Bis zur Zeile "." lesen - auch nach einem Fehler, damit der Body
    // nicht als Kommandos gelesen wird.
    for (;;) {
        ReadResult r = in.read_line(line, MAX_BODY_LINE);
        if (r == READLINE_EOF || r == READLINE_ERROR) {   // Abbruch mitten im SEND
            if (file) { fclose(file); discard_message(tmp); }
            return false;
        }
        if (r == READLINE_TOO_LONG) { ok = false; continue; }
        if (line == ".") break;
        line += '\n';
        if (ok && fwrite(line.data(), 1, line.size(), file) != line.size()) ok = false;
    }

    if (!file) return reply(s, false);
    if (fclose(file) != 0) ok = false;              // erst schliessen, dann verschieben
    if (!ok) {
        discard_message(tmp);
        return reply(s, false);
    }
    return reply(s, store_message(s.spool, to, tmp) == OK);
}

/* Antwort: <anzahl>\n<subject>\n... (ohne OK davor) */
static bool do_list(Session& s)
{
    std::vector<std::string> subjects;
    if (!s.logged_in || list_messages(s.spool, s.user, subjects) != OK) {
        return reply(s, false);
    }
    std::string answer = std::to_string(subjects.size()) + "\n";
    for (const std::string& subj : subjects) answer += subj + "\n";
    return send_all(s.fd, answer);
}

/* Antwort: OK\n<sender>\n<receiver>\n<subject>\n<body>.\n */
static bool do_read(Session& s, LineReader& in)
{
    std::string num, from, to, subject;
    if (!read_arg(in, num)) return false;

    int body = -1;
    if (!s.logged_in ||
        read_message(s.spool, s.user, to_number(num), from, to, subject, body) != OK) {
        return reply(s, false);
    }

    bool ok = send_all(s.fd, "OK\n" + from + "\n" + to + "\n" + subject + "\n");

    // Body in 64-KiB-Bloecken weiterreichen -> wenig RAM, egal wie gross.
    std::vector<char> buf(64 * 1024);
    ssize_t n;
    while (ok && (n = read(body, buf.data(), buf.size())) != 0) {
        if (n < 0 && errno == EINTR) continue;
        ok = n > 0 && send_all(s.fd, buf.data(), n);
    }
    close(body);

    // Nach "OK" kann kein ERR mehr kommen -> bei Fehler Verbindung beenden.
    return ok && send_all(s.fd, ".\n");
}

static bool do_del(Session& s, LineReader& in)
{
    std::string num;
    if (!read_arg(in, num)) return false;
    return reply(s, s.logged_in && delete_message(s.spool, s.user, to_number(num)) == OK);
}

/* Laeuft im Kind-Prozess, bis QUIT kommt oder die Verbindung weg ist. */
static void handle_client(Session& s)
{
    if (blacklist_is_blocked(s.blacklist, s.ip)) {
        reply(s, false);
        return;
    }

    LineReader in(s.fd);        // genau EIN LineReader pro Verbindung
    std::string cmd;
    bool go_on = true;

    while (go_on) {
        ReadResult r = in.read_line(cmd);
        if (r == READLINE_EOF || r == READLINE_ERROR || cmd == "QUIT") break;

        if      (cmd == "LOGIN") go_on = do_login(s, in);
        else if (cmd == "SEND")  go_on = do_send(s, in);
        else if (cmd == "LIST")  go_on = do_list(s);
        else if (cmd == "READ")  go_on = do_read(s, in);
        else if (cmd == "DEL")   go_on = do_del(s, in);
        else                     go_on = reply(s, false);   // unbekannt / zu lang
    }
}

int main(int argc, char* argv[])
{
    int port;
    if (argc == 3)
    {
        port = std::atoi(argv[1]); //wandelt den Port von Text in eine Zahl
    }
    else
    {
        port = 0;
    }

    if (port < 1 || port > 65535)
    {
        std::fprintf(stderr, "Aufruf: %s <port> <mail-spool-directoryname>\n", argv[0]);
        return 1;
    }

    std::string spool = argv[2];
    //erstellt Ordner und liefert 0 für Ordner ist angelegt, oder -1 für nicht angelegt
    int result = mkdir(spool.c_str(), 0700);
    bool already_exists = (result < 0 && errno == EEXIST); //true, wenn Error Exists

    //perror = Text plus errno (für Lesbarkeit)
    if (result < 0 && !already_exists)
    {
        std::perror("Spool-Verzeichnis kann nicht angelegt werden");
        return 1;
    }

    //wenn ein Kind endet --> SIGCHILD, wird Funktion on_sigcnld ausgeführt = Signalhandler
    signal(SIGCHLD, on_sigchld);

    //Ipv4 Adresse + TCP + Standardprotokoll
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    //struct für Ipv4 Adressen & anfangs auf 0 gesetzt
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    //Ip-Adresse liegt im Struct von einem Struct
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    //Port wird eingetragen und übersetzt
    addr.sin_port = htons(port);

    //socket gibt -1 zurück bei Fehler
    if (listen_fd < 0)
    {
        std::perror("Socket hat nicht funktioniert!");
        return 1;
    }
    //Socket wird mit Port verbunden
    //1. welcher Socket, 2. Wo liegt das Formular, 3. wie groß ist es
    if (bind(listen_fd, (sockaddr*)&addr, sizeof(addr)) < 0)
    {
        std::perror("Bind hat nicht funktioniert!");
        return 1;
    }
    //Socket nimmt Verbindung an
    if (listen(listen_fd, SOMAXCONN) < 0)
    {
        std::perror("Listen hat nicht funkioniert!");
        return 1;
    }
    //Server ist bereit
    std::printf("Server laeuft auf Port: %d\n", port);

    while (true)
    {
        //struct für client
        sockaddr_in client{};
        socklen_t len = sizeof(client);
        int fd = accept(listen_fd, (sockaddr*)&client, &len);
        if (fd < 0)
        {
            if (errno != EINTR)
            {
                std::perror("accept");
            }
            continue;
        }

        pid_t pid = fork();
        if (pid == 0)
        {
            close(listen_fd);
            Session s;
            s.fd = fd;
            s.ip = inet_ntoa(client.sin_addr);
            s.spool = spool;
            s.blacklist = spool + "/blacklist.db";
            handle_client(s);
            close(fd);
            _exit(0);
        }
        if (pid < 0)
        {
            std::perror("fork");
        }
        close(fd);                      // Parent: Socket gehoert jetzt dem Kind
    }
}