#pragma once

#include <vector>
#include "../config/types.hpp"

#define NOMINMAX 1
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#elif defined(__linux__)
#include <netdb.h>
#include <arpa/inet.h>
#endif
namespace Scheduler {
    const BackendCfg& PickMe(
        const std::vector<BackendCfg>& backends, 
        Balance algo,
        struct sockaddr_storage& client
    );
}