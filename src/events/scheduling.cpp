#include "scheduling.hpp"
#include "../core/logging.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

uint64_t hash_ipv6(const in6_addr& addr) {
    uint64_t hash = 14695981039346656037ULL;

    for (uint8_t byte : addr.s6_addr) {
        hash ^= byte;
        hash *= 1099511628211ULL;
    }

    return hash;
}


const BackendCfg& Scheduler::PickMe(
    const std::vector<BackendCfg>& backends,
    Balance algo,
    struct sockaddr_storage& client
) {
    static std::atomic_size_t lastIndex = 0;
    size_t N = backends.size();
    const BackendCfg* selected = nullptr;

    if (algo == Balance::RoundRobin) {
        // Smooth weighted Round Robin across the backends.
        // For better distribution of traffic against bursts
        int total_weights{};
        for (size_t i{}; i < N; ++i) {
            
            backends[i].currWeight.fetch_add(
                static_cast<int>(backends[i].weight),
                std::memory_order_relaxed
            );
            total_weights += backends[i].currWeight;
            if (!selected) {
                selected = &backends[i];
                lastIndex = i;
            }
            else if (selected->currWeight < backends[i].currWeight) {
                selected = &backends[i];
                lastIndex = i;
            }
        }
        selected->currWeight -= total_weights;
        return *selected;

    } else if (algo == Balance::LeastConn) {
        // Weighted Least connections.
        // Calculate the Active Connection to Weight ratio -> least one wins
        uint64_t minWeightedRatio = std::numeric_limits<uint64_t>::max(), WeightedRatio;
        for (size_t i{}; i < N; ++i) {
            uint64_t active = backends[i].activeConns.load(std::memory_order_relaxed);
            WeightedRatio = active / backends[i].weight;
            if (!selected) {
                selected = &backends[i];
                lastIndex = i;
                minWeightedRatio = WeightedRatio;
            } else if (minWeightedRatio < WeightedRatio) {
                minWeightedRatio = WeightedRatio;
                selected = &backends[i];
                lastIndex = i;
            }
        }
        return *selected;

    } else if (algo == Balance::IpHash) {
        struct sockaddr* addr = reinterpret_cast<struct sockaddr*>(&client);
        unsigned long byteAddr;
        size_t hash_v;
        if (addr->sa_family == AF_INET) {
        #if defined (_WIN32)
            byteAddr = ntohl(((struct sockaddr_in*)addr)->sin_addr.S_un.S_addr);
        #else
            byteAddr = ntohl(((struct sockaddr_in*)addr)->sin_addr.s_addr);
        #endif
            hash_v = std::hash<uint32_t>{}(byteAddr);
        } else {
            hash_v = hash_ipv6(((struct sockaddr_in6*)addr)->sin6_addr);
        }

        lastIndex = hash_v % N;
        return backends[lastIndex];
    }

    // fallback
    LogString(
        "unsupported upstream balance algorithm. fallback to ring based selection",
        LogL::ERR
    );
    lastIndex = (lastIndex + 1) % N;
    return backends[lastIndex];
}