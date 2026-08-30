#include <Server.hpp>
#include <cstdlib>
#include <iostream>

int main(int argc, char* argv[]) {
    int port = 8080;

    if (argc >= 2) {
        port = std::atoi(argv[1]);

        if (port <= 0 || port > 65535) {
            std::cerr << "Invalid port number\n";
            return 1;
        }
    }

    Server server(port);
    server.start();

    return 0;
}