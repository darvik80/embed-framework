#pragma once

#include "embed_applet/op_result.hpp"

#include <string_view>

namespace embed::applet {

/// Transport selection policy: which transport the image runs, NVS persistence
/// (`applets/transport`) and the deferred reboot that applies a `transport.set`.
///
/// The session itself belongs to IotService; a switch never swaps it in place —
/// a full reboot re-creates the stack with only the chosen transport loaded.
class TransportManager {
public:
    TransportManager() = default;

    /// Record the transport main resolved (and started) and normalize the NVS key.
    void bindCompiled(const char* name);

    [[nodiscard]] const char* active() const { return active_; }

    [[nodiscard]] bool started() const { return started_; }
    void setStarted(bool started) { started_ = started; }

    /// RPC `transport.set`: validate, persist, schedule reboot ("scheduled").
    /// `known` is the catalog lookup result for the requested name.
    OpResult set(std::string_view transport, bool known);

private:
    static void rebootTask(void* arg);

    char active_[8] = "mqtt";
    char pendingName_[8] = {};
    bool pending_ = false;
    bool started_ = false;
};

} // namespace embed::applet
