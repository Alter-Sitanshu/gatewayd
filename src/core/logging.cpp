#include "logging.hpp"

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <time.h>
#include <iostream>


#ifdef _WIN32
void Now(struct std::tm& dtime) {
    std::time_t now = std::time(0);   // Get the time now
    errno_t err = localtime_s(&dtime, &now);
    if (err) {
        std::cerr << "error fetching datetime now" << '\n';
        exit(1);
    }
}

#else
void Now(struct std::tm& dtime) {
    time_t timestamp = time(NULL);
    dtime = *localtime(&timestamp);
}

#endif


void LogString(const std::string& log, LogL level) {
    char now[50];
    struct std::tm dtime;
    Now(dtime);
    strftime(now, 50, "%b %d %H:%M:%S %Y", &dtime);

    switch (level) {
        case LogL::INFO:
            std::cout << "[INFO] " << now << ' ' << log << '\n';
            break;
        case LogL::DEBUG:
            std::cout << "[DEBUG] " << now << ' ' << log << '\n';
            break;
        case LogL::CRITICAL:
            std::cout << "[CRITICAL] " << now << ' ' << log << '\n';
            break;
        case LogL::ERR:
            std::cerr << "[ERROR] " << now << ' ' << log << '\n';
            break;
    }
}

void LogStringf(const char* const flog, LogL level, ...) {

    va_list args;
    va_start(args, level);

    char now[50];
    struct std::tm dtime;
    Now(dtime);
    strftime(now, 50, "%b %d %H:%M:%S %Y", &dtime);

    switch (level) {
        case LogL::INFO:
            fputs("[INFO] ", stdout);
            break;
        case LogL::DEBUG:
            fputs("[DEBUG] ", stdout);
            break;
        case LogL::CRITICAL:
            fputs("[CRITICAL] ", stdout);
            break;
        case LogL::ERR:
            fputs("[ERROR] ", stdout);
            break;
    }

    fprintf(stdout, "%s ", now);
    vfprintf(stdout, flog, args);
    fprintf(stdout, "%c", '\n');
    va_end(args);

}