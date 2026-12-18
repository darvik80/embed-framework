#pragma once

#include "embed/types.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace embed {

/// Connection-scoped MQTT 5 outbound topic alias table.
///
/// An alias names a topic for the lifetime of one network connection: the
/// first PUBLISH carries the alias together with the topic name, later ones
/// may carry the alias alone. Aliases are allocated in order starting at 1,
/// where 0 means "publish with the full topic name".
///
/// A slot is reserved by assign() right away but only becomes usable for
/// name-less publishes after commit(), i.e. once the registration PUBLISH
/// actually reached the broker. Callers serialize access; the class itself
/// holds no locks.
template <std::size_t MaxAliases, std::size_t TopicCapacity>
class TopicAliasMap {
public:
    struct Assignment {
        std::uint16_t alias = 0;     // 0 = publish with the full topic name
        bool registerAlias = false;  // true = send alias + topic name
    };

    /// Look up `topic` or reserve the next alias for it. Topics that do not
    /// fit TopicCapacity are never aliased.
    Assignment assign(const char* topic) noexcept {
        if (topic == nullptr || topic[0] == '\0') {
            return {};
        }
        const std::size_t len = std::strlen(topic);
        if (len >= TopicCapacity) {
            return {};
        }
        for (std::size_t i = 0; i < slots_; ++i) {
            if (std::strcmp(entries_[i].topic.data(), topic) == 0) {
                return {entries_[i].alias, !entries_[i].registered};
            }
        }
        if (exhausted_ || slots_ >= MaxAliases) {
            return {};
        }
        Entry& entry = entries_[slots_];
        std::memcpy(entry.topic.data(), topic, len + 1);
        entry.alias = static_cast<std::uint16_t>(slots_ + 1);
        entry.registered = false;
        ++slots_;
        return {entry.alias, true};
    }

    /// Confirm that the registration PUBLISH for `alias` reached the broker.
    bool commit(std::uint16_t alias) noexcept {
        if (alias == 0 || alias > slots_) {
            return false;
        }
        Entry& entry = entries_[alias - 1];
        if (entry.registered) {
            return false;
        }
        entry.registered = true;
        return true;
    }

    /// The broker refused `alias`: it and every later reservation were never
    /// registered, so drop them and allocate nothing more on this connection.
    void reject(std::uint16_t alias) noexcept {
        if (alias != 0 && alias <= slots_) {
            slots_ = alias - 1;
        }
        exhausted_ = true;
    }

    /// Fresh connection: aliases never survive a reconnect.
    void reset() noexcept {
        slots_ = 0;
        exhausted_ = false;
    }

    /// Number of reserved slots, registered or not.
    std::size_t size() const noexcept { return slots_; }

    bool exhausted() const noexcept { return exhausted_; }

private:
    struct Entry {
        embed::array<char, TopicCapacity> topic{};
        std::uint16_t alias;
        bool registered;
    };

    Entry entries_[MaxAliases > 0 ? MaxAliases : 1];
    std::size_t slots_ = 0;
    bool exhausted_ = false;
};

} // namespace embed
