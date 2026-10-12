# Builds bin/http_client and bin/http_server (C++17, g++ 11 on Ubuntu 22.04).
CXX = g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra

COMMON = src/checksum.cpp src/packet.cpp src/raw_socket.cpp src/tcp.cpp
HEADERS = $(wildcard src/*.hpp)

all: bin/http_client bin/http_server

bin/http_client: src/http_client.cpp $(COMMON) $(HEADERS)
	mkdir -p bin
	$(CXX) $(CXXFLAGS) -o $@ src/http_client.cpp $(COMMON)

bin/http_server: src/http_server.cpp $(COMMON) $(HEADERS)
	mkdir -p bin
	$(CXX) $(CXXFLAGS) -o $@ src/http_server.cpp $(COMMON)

clean:
	rm -rf bin

.PHONY: all clean
