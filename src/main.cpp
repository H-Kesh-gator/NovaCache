// main.cpp — NovaCache server entrypoint.
// Usage: novacache_server [config-file]   (falls back to defaults if omitted)

#include "novacache/server.hpp"
#include <iostream>
#include <fstream>
#include <string>

namespace {
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
} // namespace

int main(int argc, char** argv) {
    nc::ServerConfig cfg;

    int i = 1;
    if (argc >= 2 && argv[1][0] != '-') {
        ++i;
        std::ifstream in(argv[1]);
        if (!in.is_open()) {
            std::cerr << "warning: could not open config file " << argv[1] << ", using defaults\n";
        } else {
            std::string line;
            while (std::getline(in, line)) {
                std::string t = trim(line);
                if (t.empty() || t[0] == '#') continue;
                auto eq = t.find('=');
                if (eq == std::string::npos) continue;
                std::string key = trim(t.substr(0, eq));
                std::string val = trim(t.substr(eq + 1));
                if (key == "port") cfg.port = std::stoi(val);
                else if (key == "aof_path") cfg.aof_path = val;
                else if (key == "aof_flush_interval_ms") cfg.aof_flush_interval_ms = std::stoll(val);
            }
        }
    }

    try {
        while (i < argc) {
            std::string option = argv[i++];
            if (option == "--port" && i < argc) cfg.port = std::stoi(argv[i++]);
            else if (option == "--aof" && i < argc) cfg.aof_path = argv[i++];
            else if (option == "--replicaof" && i + 1 < argc) {
                cfg.primary_host = argv[i++];
                cfg.primary_port = std::stoi(argv[i++]);
            } else throw std::invalid_argument("expected --port N, --aof PATH or --replicaof HOST PORT");
        }
        if (cfg.port < 1 || cfg.port > 65535 || cfg.primary_port < 1 || cfg.primary_port > 65535)
            throw std::invalid_argument("port outside valid range");
        nc::Server server(cfg);
        server.run();
    } catch (const std::exception& ex) {
        std::cerr << "fatal: " << ex.what() << std::endl;
        return 1;
    }
    return 0;
}
