#pragma once

#include <vector>
#include "../config/types.hpp"

namespace Scheduler {
    const BackendCfg& SelectNext(const std::vector<BackendCfg>& backends, Balance algo);
}