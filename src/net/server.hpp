#pragma once

#include "sock.hpp"
#include "../core/logging.hpp"

#include <string>
#include <winsock2.h>
#include <ws2tcpip.h>


class Server : public NET::Sock {
    public:
        unsigned int backlog;
        std::string str_addr;
        std::string port;
    private:
        bool listening = false;
        NET::SCK_CFG cfg;

        void* extract_addr(struct sockaddr* const addr) {
            if (addr->sa_family == AF_INET) {
                return &((struct sockaddr_in*)addr)->sin_addr;
            }
            return &((struct sockaddr_in6*)addr)->sin6_addr;
        }

    public:
        bool isListening() {return this->listening;}
        void setService(int _serv) {this->cfg.setService(_serv);}
        void setProto(int _proto) {this->cfg.setProto(_proto);}
        void setInterface(u_long _intrfc) {this->cfg.setInterface(_intrfc);}

        // default constructor of the server (local http stream server at port 8000)
        Server(
            unsigned int _backlog,
            const std::string& addr = "localhost", 
            const std::string& port = "8000",
            const NET::SCK_CFG& cfg = NET::SCK_CFG{}
        ) : NET::Sock(
                addr, 
                cfg.service, 
                cfg.protocol, 
                port, 
                cfg.intrface
            ),
            backlog(_backlog),
            str_addr(addr + ':' + port),
            port(':' + port),
            cfg(std::move(cfg))
        {}

        void Listen() {
            if (this->listening) {
                return;
            }
            if (listen(this->get_sock(), this->backlog) == SOCKET_ERROR) {
                LogStringf("Listening: %s", LogL::CRITICAL, WSAGetLastError());
                exit(1);
            }

            set_nbio(this->get_sock());
            
            this->listening = true;
            char ipstr[INET6_ADDRSTRLEN];
            struct sockaddr_storage* ip = this->get_address();
            InetNtop(ip->ss_family, this->extract_addr((struct sockaddr*)ip), ipstr, INET6_ADDRSTRLEN);

            this->str_addr.assign(std::string(ipstr) + this->port);
            LogStringf("Server Listening on: %s", LogL::INFO, this->str_addr.c_str());
        }

        void ListenAndServe() {
            this->Listen();
            // Accept
            struct sockaddr_storage clientinfo{};
            socklen_t size = sizeof(struct sockaddr_storage);
            
            char ipstr[INET6_ADDRSTRLEN]; 
            SOCKET client;
            while(true) {
                client = accept(this->get_sock(), (struct sockaddr *)&clientinfo, &size);
                if (client == INVALID_SOCKET) {
                    perror("accept");
                    continue;
                }

                #ifdef DEBUG_APP
                struct sockaddr_storage name{};
                socklen_t name_t = sizeof(struct sockaddr);
                if (getsockname(client, (struct sockaddr* )&name, &name_t) != SOCKET_ERROR) {
                    InetNtop(name.ss_family, this->extract_addr((struct sockaddr*)&name), ipstr, INET6_ADDRSTRLEN);
                    LogStringf("Local Address: %s", LogL::DEBUG, ipstr);
                } else {
                    LogStringf("WSAError: %d", LogL::ERR, WSAGetLastError());
                }

                InetNtop(clientinfo.ss_family, this->extract_addr((struct sockaddr*)&clientinfo), ipstr, INET6_ADDRSTRLEN);
                LogStringf("Got connection from: %s",LogL::INFO,  ipstr);
                #endif

                closesocket(client);
            } 
        }
};
