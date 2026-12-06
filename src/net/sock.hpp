#ifndef SOCK_HPP
#define SOCK_HPP

// Defined macro for the Windows socket library installation
#include <cerrno>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>

#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <netdb.h>

#define SOCKET int
#define GetAddrInfo getaddrinfo
#define INVALID_SOCKET -1
#define FreeAddrInfo freeaddrinfo
#define closesocket close
#define InetNtop inet_ntop
#define SOCKET_ERROR SO_ERROR

#define WSAGetLastError() errno

typedef unsigned long u_long;
#endif

#include <string>
#include <cstring>

namespace NET {

    struct SCK_CFG {
        int service;
        int protocol;
        u_long intrface;

        SCK_CFG (int srv = SOCK_STREAM, int proto = AF_UNSPEC, u_long intrfc = INADDR_ANY)
        : service(srv), protocol(proto), intrface(intrfc) {};

        SCK_CFG(const SCK_CFG& other) {
            this->service = other.service;
            this->protocol = other.protocol;
            this->intrface = other.intrface;
        }

        void setService(int _serv) {this->service = _serv;}
        void setProto(int _proto) {this->protocol = _proto;}
        void setInterface(u_long _intrfc) {this->intrface = _intrfc;}

    };

    class Sock {

        private:
            SOCKET sockfd;
            struct sockaddr_storage *addr;

        public:
            // The domain is the name of the host or the loopback address which will be resolved later
            // Service refers to the type of socket to define: SOCK_STREAM, SOCK_DGRAM, etc.
            // Protocol is the address family that the sock wishes to cater to. AF_INET, AF_INET6 etc.
            // intrface  is supposed to represent the network interface the socket should bind to.
            // This socket should only accept connections that arrive on this particular IP address (which belongs to one network interface)
            // ex: INADDR_ANY : Socket will accept connections to any of the machine’s IPs
            Sock(const std::string& domain, int service, int protocol, const std::string& port, u_long) {
                
                struct addrinfo hints, *servinfo;
                memset(&hints, 0, sizeof(struct addrinfo));

                hints.ai_family = protocol;
                hints.ai_flags = AI_PASSIVE;
                hints.ai_socktype = service;

                int yes = 1;
                if (GetAddrInfo(domain.c_str(), port.c_str(), &hints, &servinfo) != 0) {
                    perror("Hostname resolution");
                    gai_strerror(errno);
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

                    if (bind(sock, serv->ai_addr, serv->ai_addrlen) == -1) {
                        perror("bind");
                        closesocket(sock);
                        continue;
                    }

                    break;

                }
                if (serv == NULL) {
                    perror("server start failed | reached NULL addr");
                    exit(1);
                }
                
                if (sock == INVALID_SOCKET) {
                    perror("socket invalid");
                    exit(1);
                }
                this->sockfd = sock;
                this->addr = (struct sockaddr_storage*) serv->ai_addr;
                
                FreeAddrInfo(servinfo);
            }

            ~Sock() {
                closesocket(this->sockfd);
            }
            // getter functions
            // typecast to the desired/expected address conection type
            struct sockaddr_storage* get_address() {return this->addr;}
            int get_sock() {return this->sockfd;}
    };
}

#endif