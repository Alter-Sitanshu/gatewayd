#ifdef __linux__
#include <fcntl.h>
#include <memory>
#include <queue>
#include <utility>
#include <cstring>
#include "runtime.hpp"
#include <sys/eventfd.h>
#include <mutex>
#include <thread>
#include <cerrno>
#include <sys/epoll.h>


#define MAXREVENTS 1<<10
#define INITCONNRESERVE 1<<12


// WARNING Kernel ops
bool append_epoll(int epoll_fd, int fd, uint32_t events) {
    int err;
    struct epoll_event event;

    /* Shut the valgrind up! */
    memset(&event, 0, sizeof(struct epoll_event));

    event.events  = events;
    event.data.fd = fd;

    // it will be most of the times our fault if this fails, cause either a resource allocation issue or we gave wrong information 
    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &event) < 0) [[unlikely]] {
        err = errno;
        LogStringf("epoll_ctl(EPOLL_CTL_ADD): %s", LogL::ERR, strerror(err));
        return false;
    }
    return true;
}



// WARNING Kernel ops
bool kill_epoll(int epoll_fd, int fd) {
    int err;

    // be careful ! 
    if (epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL) < 0) {
        err = errno;
        LogStringf("epoll_ctl(EPOLL_CTL_DEL): %s", LogL::ERR, strerror(err));
        return false;
    }
    return true;
}


// WARNING Kernel ops
bool chmod_epoll(int epoll_fd, int fd, uint32_t events) {
    struct epoll_event event;
    int err;
    event.events = events;
    event.data.fd = fd;

    if (epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &event) < 0) [[unlikely]] {
        err = errno;
        // if there was no entry of this fd already add it to the list
        if (err == ENOENT) [[likely]] return append_epoll(epoll_fd, fd, events);

        LogStringf("epoll_ctl(EPOLL_CTL_MOD): %s", LogL::ERR, strerror(err)); 
        return false;
    }
    
    return true;
}


void Runtime::threadEntry(void * const cls, Worker* const wrkr) {
    reinterpret_cast<Runtime*>(cls)->threadWorker(wrkr);
}

void Runtime::threadWorker(Worker* const wrkr) {
    int epoll_fd = epoll_create(1);
    if (epoll_fd < 0) {
        perror("epoll init worker");
        exit(1);
    }

    append_epoll(epoll_fd, wrkr->eventfd, EPOLLIN | EPOLLET);
    std::vector<Connection> connections;
    connections.reserve(INITCONNRESERVE);

    struct epoll_event revents[MAXREVENTS];

    // just to drain the eventfd
    unsigned long val;

    while (true) {
        // registering the connections with appropriate flags (event registration may change)
        // considering the data pressure from either sides we just update our polling flags 
        for (const Connection& connection : connections) {
            uint32_t clientEvents = 0;

            // if client socket is alive, and if route is selected check if upstream buffer has something
            // or if client socket is alive and no route is selected just check the client buffer, whether
            // we can accept more data from the client, we poll for input (POLLIN)
            if (!connection.client_eof &&
                (connection.route_selected
                    ? pendingBytes(connection.to_upstream, connection.to_upstream_offset) < MAX_QUEUED_BYTES
                    : connection.request_buffer.size() < MAX_HEADER_BYTES)) {
                clientEvents |= EPOLLIN;
            }

            // if there is something queued up in the buffer to send to the client
            // add this flag to listen for when the client socket is writeable
            if (!connection.to_client.empty()) {
                clientEvents |= EPOLLOUT;
            }

            if (connection.clientMask != clientEvents) chmod_epoll(epoll_fd, connection.client, clientEvents);

            // If there is a valid upstream connection
            if (connection.upstream != INVALID_SOCKET && connection.connected) {
                uint32_t upstreamEvents = 0;
                // if there is something to flush to the upstream check for pollout
                if (!connection.to_upstream.empty()) {
                    upstreamEvents |= EPOLLOUT;
                }
                // if upstream socket is active, and buffer queued to send to client is still not full
                // we poll for inputs from our upstream
                if (!connection.upstream_eof &&
                    pendingBytes(connection.to_client, connection.to_client_offset) < MAX_QUEUED_BYTES) {
                    upstreamEvents |= EPOLLIN;
                }

                if (connection.upstreamMask != upstreamEvents) chmod_epoll(epoll_fd, connection.upstream, upstreamEvents);
            }
        }

        std::map<SOCKET, uint32_t> map_events;
        int ready = epoll_wait(epoll_fd, revents, MAXREVENTS, -1);
        
        // handle the error
        if (ready == SOCKET_ERROR) {
            const int error = errno;
            if (error == EINTR) {
                continue;
            }
            LogStringf("epoll failed: %d, %s", LogL::ERR, error, strerror(error));
            break;
        }
        
        for (int i = 0; i < ready; ++i) {
            if (revents[i].data.fd == wrkr->eventfd) {
                // use this a notification system ! donot use this as a messaging serice
                if (eventfd_read(revents[i].data.fd, &val) < 0) {
                    int err = errno;
                    LogStringf("event read error: %s", LogL::ERR, strerror(err));
                }

                {
                    std::lock_guard<std::mutex> lock(wrkr->qmux);
                    while (!wrkr->pendingq.empty()) {
                        acceptClients(wrkr->pendingq.front(), connections);
                        wrkr->pendingq.pop();
                    }
                }


            } else {
                map_events[revents[i].data.fd] = revents[i].events;
            }
        }

        if (map_events.size() == 0) [[unlikely]] continue;
        // handle the interrupts from either the peer or the upstream of a connection
        for (size_t i{}; i < connections.size(); ++i) {
            Connection& connection = connections[i];
            // Now that i think, this is some what not IDEAL as this mutates the map
            // But the default value is 0, so it is fine ? - 11 Dec 2026
            // Yes, only if both the connection's sockets have no revent
            // the call stack is being wasted, but other than that we always need to call it - 12 Dec 2026 
            const short clientEvents = map_events.find(connection.client) == map_events.end() 
                ? 0 
                : map_events.at(connection.client);
            const short upstreamEvents = connection.upstream == INVALID_SOCKET
                ? 0                                       /* There is no upstream of this connection */
                : map_events.find(connection.upstream) == map_events.end()
                ? 0
                : map_events.at(connection.upstream);  /* Valid upstream socket of the connected peer */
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
                --i;
                continue;
            }
        }

    }

    closesocket(epoll_fd);
    for (Connection& connection : connections) {
        closeConnection(connection);
    }

}


void Runtime::StartEventLoop(unsigned int num_workers) {
    std::vector<std::unique_ptr<Server>> servers;


    // build the listeners both pointers and meta data
    buildListeners(servers);
    // The main thread holds the listeners mux. so no other thread can change that
    std::lock_guard<std::mutex> lock(this->lmux);
    std::map<SOCKET, size_t> lmap;
    for (size_t i{}; i < listeners.size(); ++i) {
        lmap[listeners[i].fd] = i;
    }


    // creating worker threads
    std::vector<std::unique_ptr<Worker>> workers;
    workers.reserve(num_workers);

    // construct the workers and register then eventfds for notifying them
    for (size_t i{}; i < num_workers; ++i) {
        std::unique_ptr<Worker> w = std::make_unique<Worker>();
        w->eventfd = eventfd(1, EFD_CLOEXEC | EFD_NONBLOCK);
        w->t = std::thread(
            &Runtime::threadEntry,
            this,
            w.get()
        );
        workers.push_back(std::move(w));
    }

  
    LogString("Event loop started...", LogL::INFO);


    int epoll_fd = epoll_create(num_workers);
    if (epoll_fd < 0) {
        perror("epoll init");
        exit(1);
    }

    // The main thread registers all the listeners to the epoll the threads try to look for the events in them
    for (const RUNTIME::ListenerInfo& listener : this->listeners) {
        // key is the fd of the listener bound to the MAIN thread
        append_epoll(epoll_fd, listener.fd, EPOLLIN);
    }

    // we will do a ring buffer assignment when selecting / assigning to threads
    size_t last_worker_i = 0;
    struct epoll_event revents[MAXREVENTS];


    while (true) {
        
        const int ready = epoll_wait(epoll_fd, revents, MAXREVENTS, -1);
        
        // handle the error
        if (ready == SOCKET_ERROR) {
            const int error = errno;
            if (error == EINTR) {
                continue;
            }
            LogStringf("epoll failed: %d, %s", LogL::ERR, error, strerror(error));
            break;
        }
        
        // accept the clients queueing in the listening sockets
        for (int i{}; i < ready; ++i) {
            if (lmap.find(revents[i].data.fd) != lmap.end()) {
                // wrap in scope to release the lock as soon as possible
                {
                    std::lock_guard<std::mutex> lock(workers.at(last_worker_i)->qmux);
                    workers[last_worker_i]->pendingq.push(lmap.at(revents[i].data.fd));
                }
                eventfd_write(workers[last_worker_i]->eventfd, 1);
                last_worker_i = (last_worker_i + 1) % num_workers;
            }
        }

    }

    // close the epoll file descriptor
    closesocket(epoll_fd);
    for (auto& w : workers) closesocket(w->eventfd);

    // cleanup all the connections before shutdown
    for (auto& serv : servers) {
        closesocket(serv->get_sock());
    }

    LogString("Event loop closed", LogL::INFO);
}

#endif
