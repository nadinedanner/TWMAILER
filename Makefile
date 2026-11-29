# TW-Mailer Pro
#   make         baut alles
#   make clean   loescht alle erzeugten Dateien

CXX      = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -g
HEADERS  = common.h storage.h auth.h

# Sobald storage.cpp, auth.cpp und blacklist.cpp fertig sind: "all: server client"
all: server_stub client

# echter Server mit LDAP und Blacklist
server: server.o common.o storage.o auth.o blacklist.o
	$(CXX) $(CXXFLAGS) -o $@ $^ -lldap -llber

# Server mit Stubs fuer Storage und Login (Passwort "test"), zum Testen
server_stub: server.o common.o stub_storage.o stub_auth.o
	$(CXX) $(CXXFLAGS) -o $@ $^

client: client.o common.o
	$(CXX) $(CXXFLAGS) -o $@ $^

%.o: %.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f *.o server server_stub client

.PHONY: all clean