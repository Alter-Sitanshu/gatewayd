#pragma once

#include "../core/logging.hpp"
#include "sock.hpp"
#include <string>

class Client : public NET::Sock {
    private:
        std::string addr;
        std::string port;
        struct NET::SCK_CFG config;

    public:
        Client(
            const std::string& cl_addr,
            const std::string& port,
            const NET::SCK_CFG& cfg = NET::SCK_CFG{}
        ) : NET::Sock (
                cl_addr, 
                cfg.service,
                cfg.protocol,
                port, 
                cfg.intrface,
                false               // Tell the constructor to treat this as a client connection
            ), 
            addr(cl_addr), 
            port(port),
            config(cfg)  
        {
            LogStringf("connected to client: %s at %s", LogL::DEBUG, addr.c_str(), port.c_str());
            set_nbio(this->get_sock());
        }

};

