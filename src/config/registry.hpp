#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include "types.hpp"

struct DirectiveSpec {
    size_t min_args, max_args;
    std::function<void(const struct Directive& d, void* const ctx)> apply;
};

struct ContextSpec {
    size_t min_args, max_args;
    std::function<void(const struct Block& b, Config& cfg)> build;
};

using DirReg = std::map<std::string /*context*/, std::map<std::string /*directive*/, DirectiveSpec>>;

using DefReg = std::map<std::string /*parent*/, std::map<std::string /*children*/, bool>>;

using BuildReg = std::map<std::string /*context name*/, ContextSpec>;

// Parent child mapping definition of the configs allowed
const DefReg REGISTRY {
    { "http", {
            {"server", true},
        }
    },
    { "events", {
            {"workers", true},
            {"log-level", true},
        }
    },
    { "server", {
            {"server_name", true},
            {"listen", true},
            {"location", true},
        }
    }, { "upstream", {
            {"server", true},
            {"balance", true}
        }
    }, { "location", {
            {"proxy_pass", true},
            // TODO: Implement this later
            // {"rate_limit", true}
    }}
};

const DirReg DIR_REGISTRY {
    {"events", {
        {"workers", {1, 1, [](auto& d, void* const ctx){
            // the ctx must be a config struct pointer
            auto& config = *static_cast<Config*>(ctx);
            const std::string& value = d.args.at(1);

            std::size_t n;
            const unsigned long workers = std::stoul(value, &n);
            if (n != value.size() || workers == 0 || workers > 10) {
                throw std::out_of_range("workers must be between 1 and 10");
            }
            config.workers = static_cast<uint8_t>(workers);
        }}},
        {"log-level", {1, 1, [](auto& d, void* const ctx) {
            auto& config = *static_cast<Config*>(ctx);
            const std::string& value = d.args.at(1);
            config.log_level = value;
        }}}
    }},
    {"upstream", {
        {"balance", {1, 1, [](auto& d, void* const ctx) {
            auto& config = *static_cast<UpstreamCfg*>(ctx);

            const std::string& val = d.args.at(1);

            if (val == "round_robin") config.algo = Balance::RoundRobin;
            else if (val == "least_conn") config.algo = Balance::LeastConn;
            else if (val == "iphash") config.algo = Balance::IpHash;
            else throw std::runtime_error("unknown balance specified");
        }}},
        {"server",  {1, 4, [](auto& d, void* const ctx) {
            auto& uconfig = *static_cast<UpstreamCfg*>(ctx);

            struct BackendCfg backend{};

            for (size_t i = 1; i < d.args.size(); i++) {
                const std::string& arg = d.args.at(i);
                size_t eq = arg.find('=');
                if (eq == std::string::npos) {
                    // assigning the upstream server's address
                    backend.host = arg;
                } else {
                    std::string name = arg.substr(0, eq);
                    std::string val = arg.substr(eq + 1, arg.size() - eq - 1);
                    if (val.empty()) throw std::invalid_argument("no value for directive argument");
                    backend.assign(name, val);
                }
            }

            uconfig.backends.push_back(backend);

        }}},
    }},
    {"server", {
        {"listen",      {1, 2, [](auto& d, void* const ctx) {
            auto& config = *static_cast<ServerCfg*>(ctx);
            struct ListenCfg listen;

            if (d.args.size() == 3) {
                // the user has specified the port and addr in this order
                listen.addr = d.args.at(2);
                listen.registerPort(d.args.at(1));
            } else {
                // the user has only specified the listening port
                // the address will be assigned to the 0.0.0.0
                listen.registerPort(d.args.at(1));
            }

            config.listens.push_back(listen);
        }}},
        {"server_name", {1, 99, [](auto& d, void* const ctx) {
            auto& config = *static_cast<ServerCfg*>(ctx);
            for (size_t i = 1; i < d.args.size(); i++) {
                config.server_names.push_back(d.args.at(i));
            }
        }}},
    }},
    {"location", {
        {"proxy_pass",  {1, 1, [](auto& d, void* const ctx) {
            auto& config = *static_cast<LocationCfg*>(ctx);

            const std::string& addr = d.args.at(1);
            
            char c; size_t i = 0;
            while(i < addr.size()) {
                c = addr.at(i);
                if (c == '/') {
                    // first occurance of /
                    // check if there is a second slash, if not throw error
                    if (i < addr.size() - 1 && addr.at(i+1) != '/') throw std::invalid_argument("malformed url"); 
                    if (i == addr.size() - 1) throw std::invalid_argument("could not find upstream name");

                    // j <= addr.size(), if j == addr.size(), substr overflows and upstream is empty
                    // after probing, i is at addr.size() or the next '/' character
                    // the length of the upstream name is i - j
                    size_t open = addr.find('[', i + 2);
                    if (open != std::string::npos) { 
                        size_t close = addr.find(']', open + 1);
                        if (close == std::string::npos)
                            throw std::invalid_argument("upstream configuration not valid. unclosed bracket");

                        std::string upstream = addr.substr(open + 1, close - open - 1);
                        config.upstream = std::move(upstream);
                        return;
                    } else {
                        // there is no opening bracket here !
                        size_t close = addr.find(']');
                        if (close != std::string::npos)
                            throw std::invalid_argument("upstream configuration not valid. close before open");

                        // this is a standalone proxy server address location mentioned
                        config.standalone = true;
                        std::string upstream = addr.substr(i + 2);
                        config.upstream = std::move(upstream);
                        return;
                    }
                }
                i++;
            }

            throw std::invalid_argument("invalid proxy_pass mentioned");

        }}},
        // TODO: Implement rate limiting for the endpoints
        // {"rate_limit",  {1, 1, [](auto& d, void* const ctx) {

        // }}},
    }},
};

const BuildReg B_REGISTRY {
    {"server", {0, 0, [](auto& b, Config& cfg) {
        struct ServerCfg serv;
        cfg.servers.push_back(serv);
    }}},
    {"upstream", {1, 1, [](auto& b, Config& cfg) {
        const std::string& uname = b.args.at(1);
        struct UpstreamCfg upstream{uname};
        auto res = cfg.upstreams.insert({uname, upstream});
        if (!res.second) {
            throw std::invalid_argument("upstream name already in use");
        }
    }}},
    {"location", {1 , 1, [](auto& b, Config& cfg) {

        const std::string& prefix = b.args.at(1);
        struct LocationCfg loc;
        loc.prefix = prefix;

        cfg.servers.back().locations.push_back(loc);
    }}}
};