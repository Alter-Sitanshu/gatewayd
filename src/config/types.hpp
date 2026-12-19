#pragma once

#include <atomic>
#include <cstdint>
#include <chrono>
#include <iostream>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>
#include <map>


struct Directive {
    std::string name;
    std::vector<std::string> args;
    size_t line;

    Directive(const std::string& _name, size_t l) : name(std::move(_name)), line(l) {};
    Directive(const char* const _name, size_t l) : name(_name), line(l) {};

};

struct Block {
    public:
        std::string name;
        std::vector<std::string> args;
        std::vector<Directive> directives;
        std::vector<Block> children;

        
        Block(const std::string& _name) : name(_name) {};
        Block(const char* const _name) : name(_name) {};

        // somewhat of a copy constructor (deep/shallow copy)
        Block(const Block& other, bool shallow = false) {
            this->name = other.name;
            if (shallow) return;
            
            this->args = other.args;
            this->directives = other.directives;
            this->children = other.children;
        }

        // assignment operator overload
        void operator= (const Block& other) {
            this->name = other.name;
            this->args = other.args;
            this->directives = other.directives;
            this->children = other.children;
        };
};


enum class Balance { RoundRobin, LeastConn, IpHash };

std::ostream& operator<< (std::ostream& out, const Balance& bal);

struct BaseCfg {};

struct BackendCfg : BaseCfg {
    std::string host;
    uint16_t port;
    uint32_t weight = 1;
    uint32_t max_fails = 3;
    std::chrono::seconds fail_timeout{10};

    // consumed by the scheduler in runtime
    mutable std::atomic_int currWeight{0};            // wasted if round robin is not selected . Not much i think
    mutable std::atomic_uint64_t activeConns{0};      // used by all schedulers
    
    BackendCfg (const std::string& _host = "0.0.0.0", uint16_t _port = 80) 
    : host(std::move(_host)), port(_port) {}; 

    BackendCfg (const std::string& _host, uint16_t _port, uint32_t w, uint32_t max_F)
    : host(std::move(_host)), port(_port), weight(w), max_fails(max_F) {};

    BackendCfg(const BackendCfg&) = delete;
    BackendCfg& operator=(const BackendCfg&) = delete;

    BackendCfg(BackendCfg&& other) noexcept
    : host(std::move(other.host)),
      port(other.port),
      weight(other.weight),
      max_fails(other.max_fails),
      fail_timeout(other.fail_timeout),
      currWeight(other.currWeight.load(std::memory_order_relaxed)),
      activeConns(other.activeConns.load(std::memory_order_relaxed)) {}

    BackendCfg& operator=(BackendCfg&& other) noexcept {
        if (this != &other) {
            host = std::move(other.host);
            port = other.port;
            weight = other.weight;
            max_fails = other.max_fails;
            fail_timeout = other.fail_timeout;
            currWeight.store(other.currWeight.load(std::memory_order_relaxed), std::memory_order_relaxed);
            activeConns.store(other.activeConns.load(std::memory_order_relaxed), std::memory_order_relaxed);
        }
        return *this;
    }

    void setFailTimeout(const std::chrono::seconds& sec) {
        this->fail_timeout = sec;
    }

    void assign(const std::string& name, const std::string& val) {
        size_t n = 0;
        const unsigned long Lval = std::stoul(val, &n);
        if (n < val.size() || Lval == 0) throw std::out_of_range("invalid value for upstream server argument");
        if (name == "port") {
            if (Lval > std::numeric_limits<uint16_t>::max()) throw std::out_of_range("invalid port");
            this->port = Lval;
        } else if (name == "weight") {
            if (Lval > std::numeric_limits<uint32_t>::max()) throw std::out_of_range("invalid weight");
            this->weight = Lval;
        } else if (name == "max_fails") {
            if (Lval > std::numeric_limits<uint32_t>::max()) throw std::out_of_range("invalid max_fails");
            this->max_fails = Lval;
        } else if (name == "fail_timeout") {
            if (Lval > 50) throw std::out_of_range("fail_timeout must be between 1 and 50 seconds");
            std::chrono::seconds dur{Lval};
            this->setFailTimeout(dur);
        } else {
            std::cerr << "Defined arguments: weight, port, max_fails, fail_timeout\n";
            throw std::invalid_argument("unknown argument for upstream server");
        }
    }

    friend std::ostream& operator<<(std::ostream& out, const BackendCfg& backend) {
        out << "Backend: " << backend.host << " Port: " << backend.port;
        out << " Weight: " << backend.weight << " Max-Fails: " << backend.max_fails;
        out << " Fail-Timeout (seconds): " << backend.fail_timeout.count(); 
        return out;
    }

};

struct UpstreamCfg : BaseCfg {
    std::string name;
    Balance algo;
    std::vector<BackendCfg> backends;

    UpstreamCfg (const std::string& _name, Balance _algo = Balance::RoundRobin) : name(_name), algo(_algo) {};
    UpstreamCfg(const UpstreamCfg&) = delete;
    UpstreamCfg& operator=(const UpstreamCfg&) = delete;
    UpstreamCfg(UpstreamCfg&&) noexcept = default;
    UpstreamCfg& operator=(UpstreamCfg&&) noexcept = default;

};

struct LocationCfg : BaseCfg {
    std::string prefix;
    std::string upstream;   // name, resolved in the link step
    bool standalone = false;
    // std::optional<RateLimitCfg> rate_limit;
    std::chrono::milliseconds proxy_timeout{30000};
};

struct ListenCfg : BaseCfg { 
    std::string addr; 
    uint16_t port;

    ListenCfg(uint16_t port = 80, const std::string& addr = "0.0.0.0") : addr(addr), port(port) {};
    void registerPort(const std::string& p_str) {
        size_t n = 0;
        const unsigned long Lval = std::stoul(p_str, &n);
        if (n < p_str.size() || Lval == 0 || \
            Lval > std::numeric_limits<uint16_t>::max()) {
            throw std::out_of_range("invalid value for server listening port");
        }
        this->port = Lval;
    }
};

struct ServerCfg : BaseCfg {
    std::vector<ListenCfg> listens;
    std::vector<std::string> server_names;
    std::vector<LocationCfg> locations;

    friend std::ostream& operator<<(std::ostream& out, const ServerCfg& serv) {
        out << "Server: Names: " << serv.server_names.size();
        out << " Listens: " << serv.listens.size();
        out << " Locations: " << serv.locations.size();
        if (serv.locations.size() > 0) {
            out << "\nLocation Proxy: " << serv.locations[0].upstream;
            out << " Prefix: " << serv.locations[0].prefix;
        }
        return out;
    }

};

struct Config {
    uint8_t workers = 1;
    std::string log_level = "INFO";
    std::map<std::string, UpstreamCfg> upstreams;
    std::vector<ServerCfg> servers;

    friend void ConfigBuild(Config& cfg, const std::string& fPath);

};