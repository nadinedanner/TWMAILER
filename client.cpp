/*
 * client.cpp - TW-Mailer Pro Client
 * Aufruf: ./client <ip> <port>
 *
 * Fragt nach Kommando und Angaben, schickt sie im Protokollformat an den
 * Server und zeigt die Antwort an. Server-Antworten werden mit einem
 * LineReader gelesen, Tastatureingaben mit std::getline.
 */

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#include "common.h"

static int sock;
static LineReader* server;

/* Eingabe mit Prompt. Bei Ctrl+D (Eingabe zu Ende) Programm beenden. */
static std::string ask(const std::string& prompt)
{
    std::string answer;
    std::cout << prompt << std::flush;
    if (!std::getline(std::cin, answer)) {
        send_all(sock, "QUIT\n");
        std::exit(0);
    }
    return answer;
}

/* Passwort ohne Anzeige: Echo im Terminal kurz ausschalten (termios). */
static std::string ask_password()
{
    termios old_mode;
    bool tty = tcgetattr(STDIN_FILENO, &old_mode) == 0;
    if (tty) {
        termios silent = old_mode;
        silent.c_lflag &= ~ECHO;
        tcsetattr(STDIN_FILENO, TCSANOW, &silent);
    }
    std::string pw = ask("Password: ");
    if (tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &old_mode);
        std::cout << "\n";
    }
    return pw;
}

/* Eine Zeile vom Server. Verbindung weg -> Programm beenden. */
static std::string receive()
{
    std::string line;
    if (server->read_line(line, MAX_BODY_LINE) != READLINE_OK) {
        std::cerr << "Connection closed by server.\n";
        std::exit(1);
    }
    return line;
}

static void transmit(const std::string& text)
{
    if (!send_all(sock, text)) {
        std::cerr << "Connection lost.\n";
        std::exit(1);
    }
}

int main(int argc, char* argv[])
{
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    if (argc != 3 || inet_pton(AF_INET, argv[1], &addr.sin_addr) != 1) {
        std::cerr << "Usage: " << argv[0] << " <ip> <port>\n";
        return 1;
    }
    addr.sin_port = htons(std::atoi(argv[2]));

    sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0 || connect(sock, (sockaddr*)&addr, sizeof(addr)) < 0) {
        std::perror("connect");
        return 1;
    }
    LineReader reader(sock);
    server = &reader;

    for (;;) {
        std::string cmd = ask("\nCommand (LOGIN, SEND, LIST, READ, DEL, QUIT): ");

        if (cmd == "LOGIN") {
            std::string user = ask("Username: ");
            transmit("LOGIN\n" + user + "\n" + ask_password() + "\n");
            std::cout << receive() << "\n";
        }
        else if (cmd == "SEND") {
            std::string to = ask("Receiver: ");
            std::string subject = ask("Subject: ");
            transmit("SEND\n" + to + "\n" + subject + "\n");
            std::cout << "Message (end with a single '.' line):\n";
            std::string line;
            do {                        // jede Zeile sofort senden
                line = ask("");
                transmit(line + "\n");
            } while (line != ".");
            std::cout << receive() << "\n";
        }
        else if (cmd == "LIST") {
            transmit("LIST\n");
            std::string first = receive();
            if (first == "ERR") {
                std::cout << "ERR\n";
                continue;
            }
            int count = std::atoi(first.c_str());
            std::cout << count << " message(s)\n";
            for (int i = 1; i <= count; i++) std::cout << "  " << i << ": " << receive() << "\n";
        }
        else if (cmd == "READ") {
            transmit("READ\n" + ask("Message number: ") + "\n");
            std::string status = receive();
            if (status != "OK") {
                std::cout << status << "\n";
                continue;
            }
            std::cout << "From:    " << receive() << "\n"
                      << "To:      " << receive() << "\n"
                      << "Subject: " << receive() << "\n\n";
            for (std::string line = receive(); line != "."; line = receive()) {
                std::cout << line << "\n";
            }
        }
        else if (cmd == "DEL") {
            transmit("DEL\n" + ask("Message number: ") + "\n");
            std::cout << receive() << "\n";
        }
        else if (cmd == "QUIT") {
            transmit("QUIT\n");
            break;
        }
        else {
            std::cout << "Unknown command.\n";
        }
    }
    close(sock);
    return 0;
}