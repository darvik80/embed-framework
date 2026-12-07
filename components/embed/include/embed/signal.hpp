#pragma once

#include "embed/message.hpp"
#include "embed/event_loop.hpp"
#include "embed/log_rate.hpp"
#include "esp_event.h"
#include "esp_log.h"
#include <typeinfo>

namespace embed {

/// Holds a unique esp_event_base_t for each message type M.
/// The base string is derived from typeid(M).name() (available since RTTI is enabled).
/// Lazily initialized on first access.
template<Message M>
struct EventBaseHolder {
    static const char* get() {
        static const char* base_str = nullptr;
        if (!base_str) {
            // Use a static buffer to hold the event base string.
            // typeid().name() returns a stable pointer for the lifetime of the program.
            base_str = typeid(M).name();
        }
        return base_str;
    }

    static esp_event_base_t eventBase() {
        return get();
    }
};

/// A signal that can be emitted to send messages of type M
/// through the event loop.
///
/// Each Signal<M> type automatically gets a unique event_base
/// derived from the message type's typeid.
///
/// Usage:
///   Signal<ButtonPressed> onButton;
///   onButton.emit({.id = 1, .pressed = true});
template<Message M>
class Signal {
public:
    Signal() : base_(EventBaseHolder<M>::eventBase()) {}

    /// Emit a message through the event loop.
    /// The message is copied into the event queue.
    /// On queue overflow the message is dropped (see EMBED_EVENT_POST_TIMEOUT_MS).
    /// @return true if posted; false if dropped — caller must reclaim owned payloads.
    bool emit(const M& msg) {
        esp_err_t err = EventLoop::instance().post<M>(base_, kEventId, msg);
        if (err != ESP_OK) {
            // Per Signal<M> — flaps under backpressure for that message type.
            static int64_t s_lastUs = 0;
            static uint32_t s_suppressed = 0;
            if (logRateAllow(s_lastUs, s_suppressed)) {
                if (s_suppressed > 0) {
                    ESP_LOGW(TAG, "post fail %s (drop, +%u)", esp_err_to_name(err),
                             static_cast<unsigned>(s_suppressed));
                    s_suppressed = 0;
                } else {
                    ESP_LOGW(TAG, "post fail %s (drop)", esp_err_to_name(err));
                }
            }
            return false;
        }
        return true;
    }

    /// Get this signal type's event base (needed for slot connection).
    esp_event_base_t eventBase() const { return base_; }

    /// Event ID used by this signal type (always 0 — type is distinguished by base).
    static constexpr int32_t eventId() { return kEventId; }

private:
    static constexpr char TAG[] = "signal";
    static constexpr int32_t kEventId = 0;
    esp_event_base_t base_;
};

} // namespace embed
