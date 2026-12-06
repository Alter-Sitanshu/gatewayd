#include <iostream>
#include <stdlib.h>
#include <stdio.h>

// Avoid defniition of min and max functions just in case you run this on windows
// Must be defined before including server cause server depends on winsock2.h header and it includes
// Windows.h so it will define the macros min and max functions which will conflict with the function
// numeric_limits<T>::max() for checking bounds in our config builder headers
#define NOMINMAX 1
#include "../net/server.hpp"
#include "../config/builder.hpp"

#ifdef _WIN32
void init() {
    // Initialize winsock
    WSAData wsa;
    int code = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (code != 0) {
        // Error initializing winsock
        perror("WSAStartup");
        exit(1);
    }
    printf("Starting gatewayd...\n");
}
#else
void init() {
    printf("Starting gatewayd...\n");
}
#endif


int main() {
    // init();
    // NET::SCK_CFG cfg {};
    // cfg.setProto(AF_INET);
    // Server srv = Server(5, "localhost", "8000", cfg);

    // srv.ListenAndServe();
    struct Config cfg;
    ConfigBuild(cfg, "C:/Users/sitanshu/Desktop/codes/gatewayd/src/config/nginx.config");
    for (auto ustream : cfg.upstreams) {
        std::cout << ustream.second.name << ' ' << ustream.second.algo << '\n';
        std::cout << ustream.second.backends.size() << '\n';
        for (auto& addr : ustream.second.backends) {
            std::cout << addr << '\n';
        }
    }
    std::cout << "Worker Threads: " << static_cast<unsigned int>(cfg.workers) << '\n';
    for(auto& serv : cfg.servers) {
        std::cout << serv << '\n';
    }
    // std::cout << ast.root.children[0].directives.size();

    return EXIT_SUCCESS;
}