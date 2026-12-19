#pragma once

#include <string>
#include "../config/types.hpp"

inline bool isequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
};

inline std::string p2s(uint16_t port) {
    return std::to_string(port);
};

static std::string hostFromAuthority(const std::string& authority) {
    size_t Lbracket = authority.find('[');
    // offset open and close respectively
    size_t offset_o{}, offset_c{};
    if (Lbracket != std::string::npos) {
        // this uri has IPv6 address mentioned
        offset_o = Lbracket + 1;
        offset_c = authority.find(']');
        return authority.substr(offset_o, offset_c - offset_o);
    }

    offset_c = authority.find(']', offset_o);
    if (offset_c == std::string::npos) return "";
    
    return authority.substr(offset_o, offset_c);
};

static void getStandaloneBackend(const std::string& addr, BackendCfg& backend) {
    size_t colon = addr.find(':');

    if (colon == std::string::npos) {
        // take out the address till the next slash -> 
        // if not there it gives back npos which is (default) of find so chill !!
        backend.host = addr.substr(0, addr.find('/'));
        
    } else {
        backend.host = addr.substr(0, colon);
        size_t slash = addr.find('/', colon + 1);
        size_t len = slash == std::string::npos ? addr.size() - colon - 1 : slash - colon - 1;
        std::string port = addr.substr(colon + 1, len);
        backend.assign("port", port);
    }
};