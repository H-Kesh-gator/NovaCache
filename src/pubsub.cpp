#include "novacache/pubsub.hpp"
#include "novacache/resp.hpp"

namespace nc {

void PubSub::subscribe(int fd, const std::string& channel) {
    channel_subs_[channel].insert(fd);
    fd_channels_[fd].insert(channel);
}

void PubSub::unsubscribe(int fd, const std::string& channel) {
    auto cit = channel_subs_.find(channel);
    if (cit != channel_subs_.end()) {
        cit->second.erase(fd);
        if (cit->second.empty()) channel_subs_.erase(cit);
    }
    auto fit = fd_channels_.find(fd);
    if (fit != fd_channels_.end()) fit->second.erase(channel);
}

void PubSub::unsubscribe_all(int fd) {
    auto fit = fd_channels_.find(fd);
    if (fit == fd_channels_.end()) return;
    for (auto& channel : fit->second) {
        auto cit = channel_subs_.find(channel);
        if (cit != channel_subs_.end()) {
            cit->second.erase(fd);
            if (cit->second.empty()) channel_subs_.erase(cit);
        }
    }
    fd_channels_.erase(fit);
}

long long PubSub::publish(const std::string& channel, const std::string& message, const SendFn& send_fn) {
    auto it = channel_subs_.find(channel);
    if (it == channel_subs_.end()) return 0;
    // Standard RESP pub/sub push: a 3-element array ["message", channel, payload].
    std::string frame = resp_array_header(3) + resp_bulk_string("message") +
                         resp_bulk_string(channel) + resp_bulk_string(message);
    long long count = 0;
    for (int fd : it->second) {
        send_fn(fd, frame);
        count++;
    }
    return count;
}

size_t PubSub::subscriber_count(const std::string& channel) const {
    auto it = channel_subs_.find(channel);
    return it == channel_subs_.end() ? 0 : it->second.size();
}

size_t PubSub::subscribed_channel_count(int fd) const {
    auto it = fd_channels_.find(fd);
    return it == fd_channels_.end() ? 0 : it->second.size();
}

std::vector<std::string> PubSub::channels_of(int fd) const {
    auto it = fd_channels_.find(fd);
    if (it == fd_channels_.end()) return {};
    return std::vector<std::string>(it->second.begin(), it->second.end());
}

} // namespace nc
