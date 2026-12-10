#include "scheduling.hpp"
#include "../core/logging.hpp"
#include <ctime>


const BackendCfg& Scheduler::SelectNext(const std::vector<BackendCfg>& backends, Balance algo) {
    static size_t lastIndex = 0;
    size_t N = backends.size();
    switch (algo) {
    case Balance::RoundRobin:
        // Round Robin across the backends
        srand(static_cast<unsigned int>(time(nullptr)));
        lastIndex = (lastIndex + static_cast<size_t>(rand() % N + 1) /*salt*/) % N;
        break;

    default:
        
        LogString(
            "unsupported upstream balance algorithm. fallback to ring based selection",
            LogL::ERR
        );
        lastIndex = (lastIndex + 1) % N;
    }

    return backends[lastIndex];
}