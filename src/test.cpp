// #define DEBUG_APPs
#include "net/server.hpp"
#include <stdexcept>
#include <string>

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

int main(int argc, char **argv) {
    init();
    std::string host("127.0.0.1");
    std::string port("8000");
    if (argc == 2) {
        host.assign(argv[1]);
    } else if (argc == 3) {
        host.assign(argv[1]);
        port.assign(argv[2]);
    } else if (argc > 3) {
        throw std::invalid_argument("many arguments");
    }

    NET::SCK_CFG cfg {
        SOCK_STREAM,
        AF_INET
    };
    Server serv(
        SOMAXCONN,
        host,
        port,
        false,
        cfg
    );
    
    #ifdef _WIN32
    DWORD tmo_ms = 5000; // Winsock expects milliseconds in a DWORD
    serv.setoption(SOL_SOCKET, SO_SNDTIMEO, &tmo_ms, sizeof(tmo_ms));
    serv.setoption(SOL_SOCKET, SO_RCVTIMEO, &tmo_ms, sizeof(tmo_ms));
    #else
    struct timeval tmo{5, 0};
    serv.setoption(SOL_SOCKET, SO_SNDTIMEO, &tmo, sizeof(tmo));
    serv.setoption(SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
    #endif
    
    serv.ListenAndServe();

}
