#pragma once

#include <stdexcept>
#ifndef SOCK_HPP
#define SOCK_HPP

// Defined macro for the Windows socket library installation
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>

#pragma comment(lib, "Ws2_32.lib")

#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <netdb.h>
#include <netinet/tcp.h>

#define SOCKET int
#define GetAddrInfo getaddrinfo
#define INVALID_SOCKET -1
#define FreeAddrInfo freeaddrinfo
#define closesocket close
#define InetNtop inet_ntop
#define SOCKET_ERROR -1

#define WSAGetLastError() errno

typedef unsigned long u_long;
#endif

#include <string>
#include <cstring>
#define WILDCARD "0.0.0.0"

#ifdef _WIN32
inline bool set_nbio(SOCKET sock) {
    u_long mode = 1;

    if (ioctlsocket(sock, FIONBIO, &mode) == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        fprintf(
            stderr,
            "ioctlsocket failed with error: %d\n",
            err
        );

        return false;
    }

    return true;
}

#elif defined(__linux__)

#include <fcntl.h>

inline bool set_nbio(int sock) {
    int flags = fcntl(sock, F_GETFL, 0);

    if (flags == -1) {
        fprintf(stderr, "fcntl(F_GETFL) failed: %d\n", errno);
        return false;
    }
    if (fcntl(sock, F_SETFL, flags | O_NONBLOCK) == -1) {
        fprintf(stderr, "fcntl(F_SETFL) failed: %d\n", errno);
        return false;
    }

    return true;
}

#endif




namespace NET {


    struct SCK_CFG {
        int service;
        int protocol;

        SCK_CFG (int srv = SOCK_STREAM, int proto = AF_UNSPEC)
        : service(srv), protocol(proto) {};

        SCK_CFG(const SCK_CFG& other) {
            this->service = other.service;
            this->protocol = other.protocol;
        }

        void setService(int _serv) {this->service = _serv;}
        void setProto(int _proto) {this->protocol = _proto;}

    };

    class Sock {

        private:
            SOCKET sockfd;
            struct sockaddr_storage addr{};

        public:
            // The domain is the name of the host or the loopback address which will be resolved later
            // Service refers to the type of socket to define: SOCK_STREAM, SOCK_DGRAM, etc.
            // Protocol is the address family that the sock wishes to cater to. AF_INET, AF_INET6 etc.
            // intrface  is supposed to represent the network interface the socket should bind to.
            // This socket should only accept connections that arrive on this particular IP address (which belongs to one network interface)
            // ex: INADDR_ANY : Socket will accept connections to any of the machine’s IPs
            Sock(
                const std::string& domain,
                int service,
                int protocol,
                const std::string& port = "80",
                bool serve = true,
                bool block = true
            ) {
                
                struct addrinfo hints, *servinfo;
                memset(&hints, 0, sizeof(hints));

                hints.ai_family = protocol;
                hints.ai_flags = AI_PASSIVE;
                hints.ai_socktype = service;
                hints.ai_protocol = IPPROTO_TCP;

                int yes = 1;
                if (GetAddrInfo(domain.c_str(), port.c_str(), &hints, &servinfo) != 0) {
                    perror("Hostname resolution");
                    gai_strerror(WSAGetLastError());
                    exit(1);
                }

                struct addrinfo* serv;
                // the int type of sock is the socket file descriptor returned by the kernel on req of
                // the socket resource. i.e it is the resource identifier and the kernel owns it.
                SOCKET sock = INVALID_SOCKET;
                for (serv = servinfo; serv != NULL; serv = serv->ai_next) {
                    if ((sock = socket(serv->ai_family, service, serv->ai_protocol)) == INVALID_SOCKET) {
                        perror("socket");
                        continue;
                    }

                    if (setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (char *) &yes, sizeof(yes)) == -1) {
                        perror("setsockopt | REUSEADDR");
                        closesocket(sock);
                        continue;
                    }

                    if (setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (char *) &yes, sizeof(yes)) == -1) [[unlikely]] {
                        perror("setsockopt | TCP_NODELAY");
                        closesocket(sock);
                        continue;
                    }

                    if (serve && bind(sock, serv->ai_addr, serv->ai_addrlen) == SOCKET_ERROR) {
                        perror("bind");
                        closesocket(sock);
                        continue;
                    }
                    if (!serve && connect(sock, serv->ai_addr, serv->ai_addrlen) == SOCKET_ERROR) {
                        perror("connect");
                        closesocket(sock);
                        continue;
                    }


                    break;

                }
                if (serv == NULL) {
                    perror("reached NULL addr");
                    throw std::runtime_error("could not connect/bind to resolved address");
                }
                
                if (sock == INVALID_SOCKET) {
                    perror("socket invalid");
                    exit(1);
                }
                this->sockfd = sock;
                std::memcpy(&this->addr, serv->ai_addr, serv->ai_addrlen);
                
                FreeAddrInfo(servinfo);

                if (!block) set_nbio(this->sockfd);
            }

            ~Sock() {}
            Sock(const Sock&) = delete;
            Sock& operator=(const Sock&) = delete;


            // getter functions
            // typecast to the desired/expected address conection type
            struct sockaddr_storage* get_address() {return &this->addr;}
            SOCKET get_sock() {return this->sockfd;}
            void setoption(int lvl, int opt, void* const val, socklen_t optlen) {
            #ifdef _WIN32
                if (setsockopt(this->sockfd, lvl, opt, reinterpret_cast<char *>(val), optlen) == -1) [[unlikely]] {
                    perror("setsockopt | SNDTIMEO");
                }
            #elif defined(__linux__)
                if (setsockopt(this->sockfd, lvl, opt, val, optlen) == -1) {
                    perror("setsockopt | SNDTIMEO");
                }
            #endif
            }
    };
}

#endif