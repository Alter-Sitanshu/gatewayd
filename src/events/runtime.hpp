#pragma once

#include <exception>
#define NOMINMAX 1

#include "filters.hpp"
#include "scheduling.hpp"
#include "../config/types.hpp"
#include "../core/logging.hpp"
#include "../http/picohttpparser.h"
#include "../net/server.hpp"
#include "../net/client.hpp"

#include <algorithm>
#include <cerrno>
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
}

#define PAGE (1 << 12)
#define MAX_HEADS 20
#define QUEUELEN SOMAXCONN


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


class Runtime {

    private:
        static constexpr size_t MAX_HEADER_BYTES = 1<<16;
        static constexpr size_t MAX_QUEUED_BYTES = 1<<16;
        static constexpr size_t READ_CHUNK_BYTES = 1<<13;

        // the socket, the addr and the port i bind to when i created a listener
        struct ListenerInfo {
            SOCKET fd;
            std::string address;
            uint16_t port;
        };

        struct Connection {
            SOCKET client = INVALID_SOCKET;
            struct sockaddr_storage clientAddr;
            SOCKET upstream = INVALID_SOCKET;
            std::unique_ptr<BackendCfg> backend;
            std::string listen_address;
            uint16_t listen_port = 0;
            std::string request_buffer;
            std::string to_upstream;
            std::string to_client;
            size_t last_parse_length = 0;
            bool route_selected = false;
            bool client_eof = false;
            bool upstream_eof = false;
            bool upstream_write_shutdown = false;
            bool client_write_shutdown = false;
            bool connected = false;
        };

        const Config& config;
        std::map<uint16_t, RUNTIME::BindInfo> binds;
        std::map<std::string, size_t> next_backend;

        
        static void closeConnection(Connection& connection) {
            closeSocket(connection.client);
            closeSocket(connection.upstream);
            connection.connected = false;
            if (connection.backend) {
                connection.backend->activeConns--;
                connection.backend.reset();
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
        bool beginUpstreamConnect(Connection& connection, const BackendCfg& backend) {
            try {
                Client upstream(
                    backend.host,
                    p2s(backend.port)
                );
                connection.upstream = upstream.get_sock();
                connection.connected = true;
                backend.activeConns++;
                connection.backend = std::make_unique<BackendCfg>(backend);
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
        bool selectRoute(Connection& connection) {

            const char *method = nullptr, *target = nullptr;
            size_t requestBufLen = 0, methodLength = 0, targetLength = 0;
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
                if (beginUpstreamConnect(connection, *candidate)) {
                    return true;
                }
            }
            return false;
        }

        static bool sendPending(SOCKET fd, std::string& pending) {
            if (pending.empty()) {
                return true;
            }

            const int sent = send(
                fd,
                pending.data(),
                static_cast<int>(pending.size()),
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

            // delete from the buffer whatever was sent ! we don't need that shit
            pending.erase(0, static_cast<size_t>(sent));
            return true;
        }

        static bool receivePending(SOCKET fd, std::string& pending, size_t capacity, bool& eof) {
            char buffer[READ_CHUNK_BYTES];
            const size_t amount = (std::min)(sizeof(buffer), capacity);
            if (amount == 0) {
                return true;
            }

            const int received = recv(fd, buffer, static_cast<int>(amount), 0);
            if (received == 0) {
                eof = true;
                return true;
            }
            if (received == SOCKET_ERROR) {
                return isWouldBlock(WSAGetLastError());
            }

            pending.append(buffer, static_cast<size_t>(received));
            return true;
        }

        // Depending on the type of event from client and upstream the flow of data is decided
        // whether to read from peer or to push to upstream, or read from upstream and push to peer
        // we donot flush everytime we receive from either side, we wait till we fill the to_client / to_upstream buffers 
        bool processConnection(Connection& connection, short clientEvents, short upstreamEvents) {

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
                    connection.connected = false;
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
                    ? MAX_QUEUED_BYTES - (std::min)(MAX_QUEUED_BYTES, connection.to_upstream.size())
                    : MAX_HEADER_BYTES - (std::min)(MAX_HEADER_BYTES, connection.request_buffer.size());
                
                // select the buffer for the reading into
                std::string& destination = connection.route_selected
                    ? connection.to_upstream
                    : connection.request_buffer;
                
                if (!receivePending(connection.client, destination, capacity, connection.client_eof)) {
                    return false;
                }

                // if we donot have the route resolved yet, try parsing for the received data
                if (!connection.route_selected && !connection.client_eof) {
                    if (!selectRoute(connection)) {
                        return false;
                    }
                } else if (!connection.route_selected && connection.client_eof) {
                    // we did not receive needed header bytes but the client sent FIN so we cannot proceed
                    LogString("client closed before sending complete request headers", LogL::ERR);
                    return false;
                }
            }

            // if the upstream is connected and has something to send we read from it into to_client buffer 
            if (connection.connected && connection.upstream != INVALID_SOCKET &&
                !connection.upstream_eof &&
                (upstreamEvents & (POLLIN | POLLHUP)) != 0) {
                const size_t capacity = MAX_QUEUED_BYTES -
                    (std::min)(MAX_QUEUED_BYTES, connection.to_client.size());
                if (!receivePending(
                        connection.upstream,
                        connection.to_client,
                        capacity,
                        connection.upstream_eof
                    )) {
                    return false;
                }
            }


            // flushing the pending queued up buffer to_upstream so we check for POLLOUT
            if (connection.connected && connection.upstream != INVALID_SOCKET &&
                !connection.to_upstream.empty() && (upstreamEvents & POLLOUT)) {
                if (!sendPending(connection.upstream, connection.to_upstream)) {
                    return false;
                }
            }

            // if the to_client buffer is not empty, check if the peer is writable yet
            if (!connection.to_client.empty() && (clientEvents & POLLOUT)) {
                if (!sendPending(connection.client, connection.to_client)) {
                    return false;
                }
            }

            // if client has sent FIN and upstream is connected, and to_upstream buffer is empty
            // we ourselves shutdown the upstream write by sending SD_SEND / SHUT_WR
            // this is relaying of the FIN signals to the upstream  
            if (connection.client_eof && connection.connected &&
                connection.upstream != INVALID_SOCKET && connection.to_upstream.empty() &&
                !connection.upstream_write_shutdown
            ) {
                shutdownWrite(connection.upstream);
                connection.upstream_write_shutdown = true;
            }

            // if upstream has sent FIN and there is nothing to flush to the peer
            // we ourselves shutdown the peer write by sending SD_SEND / SHUT_WR
            // this is relaying the FIN signals down the connection chain
            if (connection.upstream_eof && connection.to_client.empty() &&
                !connection.client_write_shutdown) {
                shutdownWrite(connection.client);
                connection.client_write_shutdown = true;
            }

            // send the signal to NOT keep the connection open ! This is DONE !!
            return !(connection.client_eof && connection.upstream_eof &&
                     connection.to_upstream.empty() && connection.to_client.empty());
        }

        // Accepts all the pending clients queueing up in the listening socket
        // Pushes the new connection onto the vector
        void acceptClients(
            const ListenerInfo& listener,
            std::vector<Connection>& connections
        ) {
            // there maybe more than one connection request waiting in queue
            // we loop through them till we do not encounter an error / we read all the queued up sockets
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
            std::vector<std::unique_ptr<Server>>& servers,
            std::vector<ListenerInfo>& listeners
        ) {
            NET::SCK_CFG socketConfig{};
            socketConfig.setProto(AF_INET);

            for (const auto& bind : binds) {
                if (bind.second.wildcard) {
                    std::unique_ptr<Server> server(new Server{
                        QUEUELEN, WILDCARD, p2s(bind.first), socketConfig
                    });
                    server->Listen();
                    listeners.push_back({server->get_sock(), WILDCARD, bind.first});
                    servers.push_back(std::move(server));
                    continue;
                }

                for (const std::string& address : bind.second.addrs) {
                    std::unique_ptr<Server> server(new Server{
                        QUEUELEN, address, p2s(bind.first), socketConfig
                    });
                    server->Listen();
                    listeners.push_back({server->get_sock(), address, bind.first});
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
        void StartEventLoop() {
            std::vector<std::unique_ptr<Server>> servers;
            std::vector<ListenerInfo> listeners;
            std::vector<Connection> connections;
            
            // build the listeners both pointers and meta data
            buildListeners(servers, listeners);

            LogString("Event loop started...", LogL::INFO);

            while (true) {

                std::vector<pollfd> pollFds;
                pollFds.reserve(listeners.size() + connections.size() * 2);

                // the actual gateway listening port and addr binded to the socket fd
                for (const ListenerInfo& listener : listeners) {
                    pollFds.push_back({listener.fd, POLLIN, 0});
                }

                // registering the connections with appropriate flags (event registration may change)
                // considering the data pressure from either sides we just update our polling flags 
                for (const Connection& connection : connections) {
                    short clientEvents = 0;

                    // if client socket is alive, and if route is selected check if upstream buffer has something
                    // or if client socket is alive and no route is selected just check the client buffer, whether
                    // we can accept more data from the client, we poll for input (POLLIN)
                    if (!connection.client_eof &&
                        (connection.route_selected
                            ? connection.to_upstream.size() < MAX_QUEUED_BYTES
                            : connection.request_buffer.size() < MAX_HEADER_BYTES)) {
                        clientEvents |= POLLIN;
                    }

                    // if there is something queued up in the buffer to send to the client
                    // add this flag to listen for when the client socket is writeable
                    if (!connection.to_client.empty()) {
                        clientEvents |= POLLOUT;
                    }
                    pollFds.push_back({connection.client, clientEvents, 0});

                    // If there is a valid upstream connection
                    if (connection.upstream != INVALID_SOCKET && connection.connected) {
                        short upstreamEvents = 0;
                        // if there is something to flush to the upstream check for pollout
                        if (!connection.to_upstream.empty()) {
                            upstreamEvents |= POLLOUT;
                        }
                        // if upstream socket is active, and buffer queued to send to client is still not full
                        // we poll for inputs from our upstream
                        if (!connection.upstream_eof && connection.to_client.size() < MAX_QUEUED_BYTES) {
                            upstreamEvents |= POLLIN;
                        }
                        pollFds.push_back({connection.upstream, upstreamEvents, 0});
                    }
                }


                #ifdef _WIN32
                const int ready = WSAPoll(
                    pollFds.data(),
                    static_cast<ULONG>(pollFds.size()),
                    -1
                );
                #else
                const int ready = poll(
                    pollFds.data(),
                    static_cast<nfds_t>(pollFds.size()),
                    -1
                );
                #endif

                // handle the error
                if (ready == SOCKET_ERROR) {
                    const int error = WSAGetLastError();
                    #if defined (_WIN32)
                        if (error == WSAEINTR || error == EINTR) {
                            continue;
                        }
                    #else
                        if (error == EINTR) {
                            continue;
                        }
                    #endif
                    LogStringf("poll failed: %d", LogL::ERR, error);
                    break;
                }

                std::map<SOCKET, short> events;
                for (const pollfd& pfd : pollFds) {
                    if (pfd.revents != 0) {
                        events[pfd.fd] = pfd.revents;
                    }
                }

                // handle the interrupts from either the peer or the upstream of a connection
                for (size_t i{}; i < connections.size(); ++i) {
                    Connection& connection = connections[i];
                    // Now that i think, this is some what not IDEAL as this mutates the map
                    // But the default value is 0, so it is fine ? - 11 Dec 2026
                    // Yes, only if both the connection's sockets have no revent
                    // the call stack is being wasted, but other than that we always need to call it - 12 Dec 2026 
                    const short clientEvents = events[connection.client];
                    const short upstreamEvents = connection.upstream == INVALID_SOCKET
                        ? 0                             /* There is no upstream of this connection */
                        : events[connection.upstream];  /* Valid upstream socket of the connected peer */
                    if ((clientEvents & POLLERR) || (upstreamEvents & POLLERR)) {
                        // the connection is dropped from either side so we drop it too !
                        closeConnection(connection);
                        connections.erase(connections.begin() + i);
                        continue;
                    }

                    if (!processConnection(connection, clientEvents, upstreamEvents)) {
                        // could not procces the connection so just close and remove it from connections
                        closeConnection(connection);
                        connections.erase(connections.begin() + i);
                        continue;
                    }
                }

                // accept the clients queueing in the listening sockets
                for (const ListenerInfo& listener : listeners) {
                    const auto event = events.find(listener.fd);
                    if (event != events.end() && (event->second & POLLIN)) {
                        acceptClients(listener, connections);
                    }
                }
            }

            // cleanup all the connections before shutdown
            for (Connection& connection : connections) {
                closeConnection(connection);
            }
            LogString("Event loop closed", LogL::INFO);
        }
};
