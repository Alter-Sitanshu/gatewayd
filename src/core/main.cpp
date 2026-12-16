#include <stdlib.h>
#include <stdio.h>

// define this macro to enable some debug logs ! cheers
#define DEBUG_APP
// Avoid defniition of min and max functions just in case you run this on windows
// Must be defined before including server cause server depends on winsock2.h header and it includes
// Windows.h so it will define the macros min and max functions which will conflict with the function
// numeric_limits<T>::max() for checking bounds in our config builder headers
#define NOMINMAX 1
#include "../config/builder.hpp"
#include "../events/runtime.hpp"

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
#elif defined(__linux__)
void init() {
    printf("Starting gatewayd...\n");
}
#endif

int main() {
    init();

    struct Config cfg;
    ConfigBuild(cfg, "C:/Users/sitanshu/Desktop/codes/gatewayd/src/config/nginx.config");    

    Runtime runtime{cfg};
    runtime.StartEventLoop(cfg.workers);

    return EXIT_SUCCESS;
}