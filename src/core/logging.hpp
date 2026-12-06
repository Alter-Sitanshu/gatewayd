#pragma once
#include <string>

enum class LogL {
    INFO = 1,
    ERR,
    CRITICAL,
    DEBUG
};

void LogString(const std::string& log, LogL level = LogL::INFO);
void LogStringf(const char* const flog, LogL level = LogL::INFO, ...);