#pragma once
// pubsub.hpp — Redis-style publish/subscribe. Independent of the key
// space entirely (channels aren't keys, messages aren't stored) —
// PUBLISH just fans a message out to whichever connections currently
// have an open SUBSCRIBE on that channel, matching real Redis
// semantics: a subscriber that wasn't listening at publish time gets
// nothing, there's no backlog or replay.

#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <functional>

namespace nc {

class PubSub {
public:
    using SendFn = std::function<void(int fd, const std::string& bytes)>;

    void subscribe(int fd, const std::string& channel);
    void unsubscribe(int fd, const std::string& channel);
    void unsubscribe_all(int fd); // called when a connection closes

    // Encodes the standard RESP pub/sub push ("message", channel,
    // payload) and hands it to send_fn for each current subscriber.
    // Returns the number of subscribers reached.
    long long publish(const std::string& channel, const std::string& message, const SendFn& send_fn);

    size_t subscriber_count(const std::string& channel) const;
    size_t subscribed_channel_count(int fd) const;
    std::vector<std::string> channels_of(int fd) const;

private:
    std::unordered_map<std::string, std::unordered_set<int>> channel_subs_;
    std::unordered_map<int, std::unordered_set<std::string>> fd_channels_;
};

} // namespace nc
