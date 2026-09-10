#include "novacache/aof.hpp"
#include "novacache/resp.hpp"
#include "novacache/util.hpp"
#include <stdexcept>
#include <vector>
#include <unistd.h>

namespace nc {

Aof::Aof(const std::string& path) : path_(path) {
    file_ = std::fopen(path_.c_str(), "ab"); // create if missing, always append
    if (!file_) throw std::runtime_error("Aof: cannot open " + path_ + " for append");
}

Aof::~Aof() {
    if (file_) {
        std::fflush(file_);
        std::fclose(file_);
    }
}

void Aof::append_command(const std::vector<std::string>& args) {
    std::string frame = resp_array_header(args.size());
    for (auto& a : args) frame += resp_bulk_string(a);
    std::fwrite(frame.data(), 1, frame.size(), file_);
    std::fflush(file_); // out of our process and into the OS page cache — survives a SIGKILL/crash
}

void Aof::flush() {
    std::fflush(file_);
    fsync(fileno(file_));
}

size_t Aof::replay(const std::function<void(const std::vector<std::string>&)>& apply_fn) {
    FILE* f = std::fopen(path_.c_str(), "rb");
    if (!f) return 0; // no AOF yet — fresh start

    RespParser parser;
    char chunk[8192];
    size_t n;
    while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0) parser.feed(chunk, n);
    std::fclose(f);

    size_t count = 0;
    std::vector<std::string> args;
    while (true) {
        if (!parser.try_parse_command(args)) break; // either exhausted or a torn final record — stop either way
        if (!args.empty()) {
            apply_fn(args);
            count++;
        }
    }
    return count;
}

} // namespace nc
