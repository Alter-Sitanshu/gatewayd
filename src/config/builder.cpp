#include "../core/logging.hpp"
#include "builder.hpp"
#include "ast_parser.hpp"
#include "registry.hpp"
#include "types.hpp"

#include <cassert>
#include <cstddef>
#include <functional>
#include <stdexcept>
#include <ostream>

#define SERVER   "server"
#define LOC      "location"
#define UPSTREAM "upstream"


std::ostream& operator<<(std::ostream& out, const Balance& bal) {
    switch (bal) {
    case Balance::RoundRobin:
        out << "Round Robin";
        break;
    case Balance::IpHash:
        out << "IP Hashing";
        break;
    case Balance::LeastConn:
        out << "Least Connections";
        break;
    default:
        out << "Unkown Balance";
        break;
    }

    return out;
};


void ConfigBuild(Config& cfg, const std::string& fPath) {
    // config is the root configuration as defined by the user
    AST syntax_t(fPath);
    syntax_t.build();

    LogString("Config Syntax Tree Built", LogL::INFO);

    std::function<void(const struct Block&)> walk = [&](const struct Block& context) {

        auto it = B_REGISTRY.find(context.name);
        if (it != B_REGISTRY.end()) {
            // if there is a need to build this configuration, build it
            auto& spec = B_REGISTRY.at(context.name);
            size_t arglen = context.args.size() - 1;    // because the first argument is the context name
            if (arglen < spec.min_args || arglen > spec.max_args) {
                std::cerr << "cannot build context: " << context.name << '\n';
                throw std::invalid_argument("too many/less arguments provided");
            }
            
            spec.build(context, cfg);
        }
        
        // Depth wise construct the lowest level child block first
        for (auto& child : context.children) {
            walk(child);
        }

        // for a leaf context block with no child / after building all children of this block
        // build and define the directives
        for (auto& dir : context.directives) {
            auto& dspec = DIR_REGISTRY.at(context.name).at(dir.name);
            size_t arglen = dir.args.size() - 1;        // because the first argument is the directive name
            if (arglen < dspec.min_args || arglen > dspec.max_args) {
                std::cerr << "cannot define the directive: " << dir.name << " in " << context.name;
                throw std::invalid_argument("too many/less arguments");
            }
            if (context.name == SERVER) {
                dspec.apply(dir, &(cfg.servers.back()));
            } else if (context.name == UPSTREAM) {
                // name of the upstream is in the first argument of the args attribute
                dspec.apply(dir, &(cfg.upstreams.at(context.args.at(1))));
            } else if (context.name == LOC) {
                dspec.apply(dir, &(cfg.servers.back().locations.back()));
            } else {
                dspec.apply(dir, &cfg);
            }
        }

    };

    walk(syntax_t.root);
    // assert that if any upstream context is mentioned in the config it has atleast one backend definition
    for (auto& x : cfg.upstreams) {
        assert (x.second.backends.size() > 0 || "empty upstream. atleast one backend definition is needed");
    }
    LogString("Configuration building successful", LogL::INFO);

}