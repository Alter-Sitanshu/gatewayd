#pragma once

#include "sock.hpp"
#include "../core/logging.hpp"
#include "../http/picohttpparser.h"

#include <string>

#define MAX_HEADERS 20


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

        void handle_client(SOCKET client) {
            phr_header headers[MAX_HEADERS]{};
            size_t headersLen = MAX_HEADERS;
            size_t requestBufLen = 0, methodLength = 0, targetLength = 0;
            int minorVersion = 0;
            const char* method;
            const char* path;
            
            int rstatus = -2;
            std::string req{};
            char readbuf[4096];
            while (true) {
                int n = recv(client, readbuf, sizeof(readbuf), 0);
                if (n <= 0) break;

                req.append(readbuf, n);
                rstatus = phr_parse_request(
                    req.c_str(), 
                    req.size(), 
                    &method, 
                    &methodLength, 
                    &path,
                    &targetLength, 
                    &minorVersion,
                    headers, 
                    &headersLen,
                    requestBufLen
                );
                if (rstatus > 0) [[likely]] break;
                if (rstatus == -1) [[unlikely]] break;
                requestBufLen = req.size();
            }

            static const std::string response =
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: text/plain\r\n"
                "Content-Length: 12\r\n"
                "Connection: close\r\n"
                "\r\n"
                "Hello World!";

            // 2. Send the HTTP response
            size_t offset = 0;
            while (offset < response.size()) {
                int n = send(
                    client,
                    response.data() + offset,
                    static_cast<int>(response.size() - offset),
                    0
                );
                if (n == SOCKET_ERROR || n == 0) [[unlikely]] {
                    closesocket(client);
                    return;
                }
                offset += static_cast<size_t>(n);
            }

            // 3. Gracefully half-close the sending direction (sends FIN)
        #ifdef _WIN32
            shutdown(client, SD_SEND);
        #else
            shutdown(client, SHUT_WR);
        #endif

            // 5. Safe to close without resetting the connection or leaking handles
            closesocket(client);
        }

    public:
        bool isListening() {return this->listening;}
        void setService(int _serv) {this->cfg.setService(_serv);}
        void setProto(int _proto) {this->cfg.setProto(_proto);}

        // remove copying as this will own the file descriptor
        Server(const Server&) = delete;
        Server& operator=(const Server&) = delete;

        // default constructor of the server (local http stream server at port 8000)
        Server(
            unsigned int _backlog,
            const std::string& addr = "localhost", 
            const std::string& port = "8000",
            bool blocking = true,
            const NET::SCK_CFG& cfg = NET::SCK_CFG{}
        ) : NET::Sock(
                addr, 
                cfg.service, 
                cfg.protocol, 
                port,
                true,
                blocking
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
            
            SOCKET client;
           
            while (true) {
                client = accept(
                    this->get_sock(),
                    reinterpret_cast<struct sockaddr*>(&clientinfo),
                    &size
                );

                if (client == INVALID_SOCKET) [[unlikely]] continue;

                handle_client(client);
            }
        }
};
