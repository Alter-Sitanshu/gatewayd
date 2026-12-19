#pragma once

#include <atomic>
#include <exception>
#include <sys/poll.h>
#include <thread>
#include <mutex>
#include <queue>
#include <list>
#include <unordered_map>
#define NOMINMAX 1

#include "filters.hpp"
#include "scheduling.hpp"
#include "../config/types.hpp"
#include "../core/logging.hpp"
#include "../http/picohttpparser.h"
#include "../net/server.hpp"
#include "../net/client.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#ifdef __linux__
#include <poll.h>
#endif

namespace RUNTIME {
    struct BindInfo {
        bool wildcard = false;
        std::set<std::string> addrs;
    };

    // the socket, the addr and the port i bind to when i created a listener
    struct ListenerInfo {
        SOCKET fd;
        std::string address;
        uint16_t port;
    };
}

#define PAGE (1 << 12)
#define MAX_HEADS 20
#define QUEUELEN SOMAXCONN
#define CONNCUSHION 400

bool append_epoll(int efd, int fd, uint32_t evnts);
bool kill_epoll(int efd, int fd);
bool chmod_epoll(int efd, int fd, uint32_t evnts);


inline std::string find_header(const phr_header* headers, size_t count, const std::string& name) {
    for (size_t i = 0; i < count; ++i) {
        if (headers[i].name != nullptr &&
            isequals(std::string(headers[i].name, headers[i].name_len), name)) {
            return std::string(headers[i].value, headers[i].value_len);
        }
    }
    return std::string();
}

static bool isWouldBlock(int error) {
    #ifdef _WIN32
        return error == WSAEWOULDBLOCK;
    #else
        return error == EWOULDBLOCK || error == EAGAIN;
    #endif
}


static void closeSocket(SOCKET& fd) {
    if (fd != INVALID_SOCKET) {
        closesocket(fd);
        fd = INVALID_SOCKET;
    }
}

static void shutdownWrite(SOCKET fd) {
    #ifdef _WIN32
        shutdown(fd, SD_SEND);
    #else
        shutdown(fd, SHUT_WR);
    #endif
}


#define MAXPOOLSIZE 4096
enum class ConnState { HEALTHY, BUSY, DEAD, CONNECTING };

struct PoolConn {
    ConnState health = ConnState::HEALTHY;
    SOCKET sock;

    PoolConn(ConnState st, SOCKET sck) : health(st), sock(sck) {};

};


class Runtime {

    private:
        static constexpr size_t MAX_HEADER_BYTES = 1<<16;
        static constexpr size_t MAX_QUEUED_BYTES = 1<<16;
        static constexpr size_t READ_CHUNK_BYTES = 1<<13;

        struct Connection {
            SOCKET client = INVALID_SOCKET;
            uint32_t clientMask{};
            struct sockaddr_storage clientAddr;
            SOCKET upstream = INVALID_SOCKET;
            uint32_t upstreamMask{};
            const BackendCfg* backend = nullptr;
            PoolConn* conn = nullptr;
            std::string listen_address;
            uint16_t listen_port = 0;
            std::string request_buffer;
            std::string to_upstream;
            std::string to_client;
            size_t to_upstream_offset = 0;
            size_t to_client_offset = 0;
            size_t last_parse_length = 0;
            bool route_selected = false;
            bool client_eof = false;
            bool upstream_eof = false;
            bool upstream_write_shutdown = false;
            bool client_write_shutdown = false;
            bool connected = false;
        };

        struct Worker {
            int eventfd;
            std::thread t;
            std::atomic_bool alive{true};
            std::queue<size_t> pendingq;
            std::mutex qmux;
        };

        const Config& config;
        std::map<uint16_t, RUNTIME::BindInfo> binds;
        std::vector<RUNTIME::ListenerInfo> listeners;
        std::mutex lmux;


        static void closeConnection(Connection& connection, bool healthySrv, bool fromPool = false) {
            closeSocket(connection.client);
            if (connection.upstream != INVALID_SOCKET) {
                if (!fromPool) [[unlikely]] closeSocket(connection.upstream);
                else [[likely]] {
                    // return the connection to the pool
                    if (connection.conn) {
                        connection.conn->health = healthySrv ? ConnState::HEALTHY : ConnState::DEAD;
                        if (!healthySrv) {
                            closeSocket(connection.conn->sock);
                            connection.conn->sock = INVALID_SOCKET;
                        }
                    }
                    connection.conn = nullptr;
                }
                connection.connected = false;
                if (connection.backend) connection.backend->activeConns.fetch_sub(1, std::memory_order_relaxed);
                connection.upstream = INVALID_SOCKET;
                connection.backend = nullptr;
            }
        }


        /* 
        Resolving the Vserver based on the host name (matched with the server names of the configuration).
        If a server's listen address matches exactly, but no server name matches
        the proxy will not change the fallback server (if already set). Hence the fallback will always be the 
        first wildcard match or first exact match <- behavior depends on the sequence of definition
        in the configuration file, if the wildcard is defined first that is set to fallback
        if the exact listen addr is defined first that is selected as the fallback
        */
        const ServerCfg* resolveServer(const Connection& connection, const std::string& host) const {
            const ServerCfg* fallback = nullptr;

            for (const ServerCfg& server : config.servers) {
                bool listensHere = false;
                for (const ListenCfg& listen : server.listens) {
                    // either connection received at wildcard or the listener listens at wildard or exact match
                    // but if there is an exact match 
                    const bool addressMatches =
                        listen.addr == WILDCARD ||
                        isequals(listen.addr, connection.listen_address);
                    if (listen.port == connection.listen_port && addressMatches) {
                        listensHere = true;
                        break;
                    }
                }
                
                // if not a valid server listen, skip
                if (!listensHere) continue;

                // set the fallback server first
                if (!fallback) fallback = &server;

                // if there is match of server name with the host, this is the desired server return !
                for (const std::string& serverName : server.server_names) {
                    if (!host.empty() && isequals(serverName, host)) {
                        return &server;
                    }
                }
            }

            // return to fallback server
            return fallback;
        }

        // Make the upstream Client and register to connection.upstream socket 
        bool beginUpstreamConnect(
            Connection& connection, 
            const BackendCfg& backend,
            std::unordered_map<std::string, std::list<PoolConn>>* const pools = nullptr,
            bool trackBackend = true
        ) {
            try {
                if (pools) [[likely]] {
                    // if there is a connection pool maintained
                    // check for any available healthy connection
                    std::string key {backend.host + p2s(backend.port)};
                        if (pools->find(key) == pools->end()) [[unlikely]] {
                            std::list<PoolConn> pool;
                        pools->insert({
                            key,
                                std::move(pool)
                        });
                    }

                    auto& pool = pools->at(key);
                    PoolConn* heir_conn{};
                    PoolConn* dead = nullptr;
                    for (auto& conn : pool) {
                        if (conn.health == ConnState::HEALTHY) {
                            heir_conn = &conn;
                            break;
                        } else if (!dead && conn.health == ConnState::DEAD) {
                            dead = &conn;
                        }
                    }
                    if (!heir_conn && pool.size() < MAXPOOLSIZE) [[unlikely]] {
                        Client upstream(
                            backend.host,
                            p2s(backend.port),
                            false
                        );
                        // add the heir connection to the vector
                        pool.emplace_back(ConnState::BUSY, upstream.get_sock());
                        heir_conn = &pool.back();
                    } else if (!heir_conn) {
                        if (!dead) return false;
                        // reclaim a connection
                        Client upstream(
                            backend.host,
                            p2s(backend.port),
                            false
                        );
                        // add the heir connection to the vector
                        closeSocket(dead->sock);
                        dead->health = ConnState::BUSY;
                        dead->sock = upstream.get_sock();
                        heir_conn = dead;
                    }

                    heir_conn->health = ConnState::BUSY;
                    connection.upstream = heir_conn->sock;
                    connection.conn = heir_conn;
                } else [[unlikely]] {
                    Client upstream(
                        backend.host,
                        p2s(backend.port),
                        false
                    );

                    connection.upstream = upstream.get_sock();
                }
                
                if (trackBackend) {
                    backend.activeConns.fetch_add(1, std::memory_order_relaxed);
                    connection.backend = &backend;
                }
                connection.connected = true;

                return true;

            } catch(const std::exception& e) {
                LogStringf(
                    "could not connect to upstream %s:%hu",
                    LogL::ERR,
                    backend.host.c_str(),
                    backend.port
                );
                connection.connected = false;
                return false;
            }
        }

        // Resolve the headers received from the peer client (user), if neccessary headers are received
        // try resolving the VServer among the configurations
        // select the matching location context block based on the prefix received in the request bytes
        // select the backend configuration from the matched location (standalone) or resolve from upstream name
        bool selectRoute(
            Connection& connection, 
            std::unordered_map<std::string, std::list<PoolConn>>* const pools = nullptr
        ) {

            const char *method = nullptr, *target = nullptr;
            size_t methodLength = 0, targetLength = 0;
            int minorVersion = 0;

            phr_header headers[MAX_HEADS]{};
            size_t headerCount = MAX_HEADS;

            const int parsed = phr_parse_request(
                connection.request_buffer.c_str(),
                connection.request_buffer.size(),
                &method,
                &methodLength,
                &target,
                &targetLength,
                &minorVersion,
                headers,
                &headerCount,
                connection.last_parse_length
            );

            if (parsed == -2) {
                connection.last_parse_length = connection.request_buffer.size();
                return connection.request_buffer.size() < MAX_HEADER_BYTES;
            }
            if (parsed < 0) {
                LogString("invalid HTTP request; dropping connection", LogL::ERR);
                return false;
            }

            const std::string host = hostFromAuthority(find_header(headers, headerCount, "authority"));
            const std::string requestTarget(target, targetLength);
            const ServerCfg* server = resolveServer(connection, host);
            if (server == nullptr) {
                LogString("no virtual server matches the request listener", LogL::ERR);
                return false;
            }

            // resolve the location target of the user request
            const LocationCfg* selectedLocation = nullptr;
            for (const LocationCfg& location : server->locations) {
                if (requestTarget.compare(0, location.prefix.size(), location.prefix) == 0 &&
                    (selectedLocation == nullptr || location.prefix.size() > selectedLocation->prefix.size())) {
                    // either this is the first match i got or this is a better (longer) of the request target
                    selectedLocation = &location;
                }
            }

            // assert some location atleast matched
            if (selectedLocation == nullptr) {
                LogString("no location matches the request target", LogL::ERR);
                return false;
            }

            // choose the upstream of the selected server's matched location block context
            BackendCfg backend{};
            std::vector<const BackendCfg*> candidates;
            if (selectedLocation->standalone) {
                getStandaloneBackend(selectedLocation->upstream, backend);
                candidates.push_back(&backend);
            } else {
                auto upstreamIt = config.upstreams.find(selectedLocation->upstream);
                if (upstreamIt == config.upstreams.end() || upstreamIt->second.backends.empty()) {
                    LogStringf(
                        "configured upstream is missing or has no backends: %s",
                        LogL::ERR,
                        selectedLocation->upstream.c_str()
                    );
                    return false;
                }
                const BackendCfg& selectedBackend = Scheduler::PickMe(
                    upstreamIt->second.backends,
                    upstreamIt->second.algo,
                    connection.clientAddr
                );
                candidates.push_back(&selectedBackend);
                for (const BackendCfg& fallback : upstreamIt->second.backends) {
                    if (&fallback != &selectedBackend) {
                        candidates.push_back(&fallback);
                    }
                }
            }

            // swap the headers and (if any) the contents of received from the peer (client)
            connection.to_upstream.swap(connection.request_buffer);
            // after this, the to_upstream buffer will be used to receive the peer's input bytes
            connection.route_selected = true;
            for (const BackendCfg* candidate : candidates) {
                if (beginUpstreamConnect(
                        connection,
                        *candidate,
                        pools,
                        !selectedLocation->standalone
                    )) {
                    return true;
                }
            }
            return false;
        }

        static inline size_t pendingBytes(const std::string& pending, size_t offset) {
            return pending.size() - offset;
        }

        static bool sendPending(SOCKET fd, std::string& pending, size_t& offset) {
            const size_t remaining = pendingBytes(pending, offset);
            if (remaining == 0) {
                pending.clear();
                offset = 0;
                return true;
            }

            const int sent = send(
                fd,
                pending.data() + offset,
                static_cast<int>(remaining),
                0
            );
            if (sent == SOCKET_ERROR) {
                const int error = WSAGetLastError();
                return isWouldBlock(error);
            }
            // nothing was sent
            if (sent == 0) {
                return false;
            }

            offset += static_cast<size_t>(sent);
            if (offset == pending.size()) {
                pending.clear();
                offset = 0;
            } else if (offset >= pending.size() / 2) {
                pending.erase(0, offset);
                offset = 0;
            }
            return true;
        }

        static int receivePending(SOCKET fd, std::string& pending, size_t capacity, bool& eof) {
            char buffer[READ_CHUNK_BYTES];
            const size_t amount = (std::min)(sizeof(buffer), capacity);
            if (amount == 0) [[unlikely]] {
                return 0;
            }

            const int received = recv(fd, buffer, static_cast<int>(amount), 0);
            if (received == 0) {
                eof = true;
                return 0;
            }
            if (received == SOCKET_ERROR) [[unlikely]] {
                return isWouldBlock(WSAGetLastError()) ? 0 : -1;
            }

            pending.append(buffer, static_cast<size_t>(received));
            return received;
        }

        // Depending on the type of event from client and upstream the flow of data is decided
        // whether to read from peer or to push to upstream, or read from upstream and push to peer
        // we donot flush everytime we receive from either side, we wait till we fill the to_client / to_upstream buffers 
        bool processConnection(
            Connection& connection, 
            uint32_t clientEvents,
            uint32_t upstreamEvents,
            /* please specify the pool pointer if you are maintaining a connection pool
               so that we can check first with that when beginning a upstream connection */
            std::unordered_map<std::string, std::list<PoolConn>>* const pools = nullptr
        ) {

            // if any of the sockets has been closed/ is invalid(stale) just return false 
            // closing the connection will result in error now
            if ((clientEvents & POLLNVAL) || (upstreamEvents & POLLNVAL)) {
                return false;
            }

            // received FIN from the upstream backend or their was a error during poll
            // set the connection.connected field to false to prevent unwanted reads / further polling
            if (upstreamEvents & (POLLOUT | POLLERR | POLLHUP)) {
                int socketError = 0;
                socklen_t errorLength = sizeof(socketError);
                if (getsockopt(
                        connection.upstream,
                        SOL_SOCKET,
                        SO_ERROR,
                        reinterpret_cast<char*>(&socketError),
                        &errorLength
                    ) == SOCKET_ERROR || socketError != 0) {
                    LogStringf("upstream connect failed: %d", LogL::ERR, socketError);
                    return false;
                }
            }

            // client has not yet sent FIN and there is input queued so we read it
            if (!connection.client_eof &&
                (clientEvents & (POLLIN | POLLHUP)) != 0) 
            {
                // if the route is resolved we listen for data from the peer and the queue byte cap is limit
                // if the headers is not sent completely we listen till max header byte capacity
                // in first case we read into to_upstream buffer
                // in the second case we read into request_buffer
                const size_t capacity = connection.route_selected
                    ? MAX_QUEUED_BYTES - (std::min)(
                        MAX_QUEUED_BYTES,
                        pendingBytes(connection.to_upstream, connection.to_upstream_offset)
                    )
                    : MAX_HEADER_BYTES - (std::min)(MAX_HEADER_BYTES, connection.request_buffer.size());
                
                // select the buffer for the reading into
                std::string& destination = connection.route_selected
                    ? connection.to_upstream
                    : connection.request_buffer;
                
                if (receivePending(
                    connection.client, 
                    destination, 
                    capacity, connection.client_eof
                ) == -1) {
                    return false;
                }

                // if we donot have the route resolved yet, try parsing for the received data
                if (!connection.route_selected && !connection.client_eof) {
                    if (!selectRoute(connection, pools)) {
                        return false;
                    }
                } else if (!connection.route_selected && connection.client_eof) {
                    // we did not receive needed header bytes but the client sent FIN so we cannot proceed
                    LogStringf(
                        "client closed before sending complete request headers: buflen: %lu, %lu, %lu", 
                        LogL::ERR, connection.request_buffer.size(), connection.to_upstream.size(), connection.to_client.size()
                    );
                    return false;
                }
            }

            // if the upstream is connected and has something to send we read from it into to_client buffer 
            if (connection.connected && connection.upstream != INVALID_SOCKET &&
                !connection.upstream_eof &&
                (upstreamEvents & (POLLIN | POLLHUP)) != 0) {
                const size_t capacity = MAX_QUEUED_BYTES -
                    (std::min)(
                        MAX_QUEUED_BYTES,
                        pendingBytes(connection.to_client, connection.to_client_offset)
                    );
                if (receivePending(
                        connection.upstream,
                        connection.to_client,
                        capacity,
                        connection.upstream_eof
                    ) == -1) {
                    return false;
                }
            }


            // flushing the pending queued up buffer to_upstream so we check for POLLOUT
            if (connection.connected && connection.upstream != INVALID_SOCKET &&
                pendingBytes(connection.to_upstream, connection.to_upstream_offset) > 0 &&
                (upstreamEvents & POLLOUT)) {
                if (!sendPending(
                        connection.upstream,
                        connection.to_upstream,
                        connection.to_upstream_offset
                    )) {
                    return false;
                }
            }

            // if the to_client buffer is not empty, check if the peer is writable yet
            if (pendingBytes(connection.to_client, connection.to_client_offset) > 0 &&
                (clientEvents & POLLOUT)) {
                if (!sendPending(
                        connection.client,
                        connection.to_client,
                        connection.to_client_offset
                    )) {
                    return false;
                }
            }

            // if client has sent FIN and upstream is connected, and to_upstream buffer is empty
            // we ourselves shutdown the upstream write by sending SD_SEND / SHUT_WR
            // this is relaying of the FIN signals to the upstream  
            if (connection.client_eof && connection.connected &&
                connection.upstream != INVALID_SOCKET &&
                pendingBytes(connection.to_upstream, connection.to_upstream_offset) == 0 &&
                !connection.upstream_write_shutdown
            ) {
                shutdownWrite(connection.upstream);
                connection.upstream_write_shutdown = true;
            }

            // if upstream has sent FIN and there is nothing to flush to the peer
            // we ourselves shutdown the peer write by sending SD_SEND / SHUT_WR
            // this is relaying the FIN signals down the connection chain
            if (connection.upstream_eof &&
                pendingBytes(connection.to_client, connection.to_client_offset) == 0 &&
                !connection.client_write_shutdown) {
                shutdownWrite(connection.client);
                connection.client_write_shutdown = true;
            }

            // send the signal to NOT keep the connection open ! This is DONE !!
            return !(connection.client_eof && connection.upstream_eof &&
                     pendingBytes(connection.to_upstream, connection.to_upstream_offset) == 0 &&
                     pendingBytes(connection.to_client, connection.to_client_offset) == 0);
        }

        // Accepts all the pending clients queueing up in the listening socket
        // Pushes the new connection onto the vector
        void acceptClients(
            const unsigned long& listener_i,
            std::vector<Connection>& connections
        ) {
            // there maybe more than one connection request waiting in queue
            // we loop through them till we do not encounter an error / we read all the queued up sockets
            
            const RUNTIME::ListenerInfo& listener = this->listeners[listener_i];

            while (true) {
                struct sockaddr_storage clientAddress{};
                socklen_t clientAddressLength = sizeof(clientAddress);
                const SOCKET client = accept(
                    listener.fd,
                    (struct sockaddr*)&clientAddress,
                    &clientAddressLength
                );
                if (client == INVALID_SOCKET) {
                    const int error = WSAGetLastError();
                    if (!isWouldBlock(error)) {
                        LogStringf("accept failed: %d", LogL::ERR, error);
                    }
                    return;
                }
                if (!set_nbio(client)) {
                    closesocket(client);
                    continue;
                }

                Connection connection;
                connection.client = client;
                std::memcpy(&connection.clientAddr, &clientAddress, clientAddressLength);
                connection.listen_address = listener.address;
                connection.listen_port = listener.port;
                connections.push_back(std::move(connection));
            }
        }

        // construct the servers vector which contain the actual listening server object pointers
        // and the listeners which contain the meta data about those servers 
        void buildListeners(
            std::vector<std::unique_ptr<Server>>& servers
        ) {
            NET::SCK_CFG socketConfig{};
            socketConfig.setProto(AF_INET);

            for (const auto& bind : binds) {
                if (bind.second.wildcard) {
                    std::unique_ptr<Server> server(new Server{
                        QUEUELEN, WILDCARD, p2s(bind.first), false, socketConfig
                    });
                    server->Listen();
                    this->listeners.push_back({server->get_sock(), WILDCARD, bind.first});
                    servers.push_back(std::move(server));
                    continue;
                }

                for (const std::string& address : bind.second.addrs) {
                    std::unique_ptr<Server> server(new Server{
                        QUEUELEN, address, p2s(bind.first), false, socketConfig
                    });
                    server->Listen();
                    this->listeners.push_back({server->get_sock(), address, bind.first});
                    servers.push_back(std::move(server));
                }
            }
        }

    public:
        explicit Runtime(const Config& cfg) : config(cfg) {
            for (const ServerCfg& server : config.servers) {
                for (const ListenCfg& listen : server.listens) {
                    RUNTIME::BindInfo& bind = binds[listen.port];
                    if (listen.addr == WILDCARD) {
                        bind.wildcard = true;
                    } else {
                        bind.addrs.insert(listen.addr);
                    }
                }
            }
        }

        // MAIN EVENT LOOP HANDLER
        void StartEventLoop(unsigned int num_workers = 1);
        static void threadEntry(void* const cls, Worker* const wrkr);
        void threadWorker(Worker* const wrkr);
        static void gracefulShutdown(int);
};
