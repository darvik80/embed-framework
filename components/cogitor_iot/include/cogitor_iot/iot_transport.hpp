#pragma once

#include "embed/embed.hpp"

#include <cstdint>
#include <string_view>

namespace cogitor::iot {

/// Transport-neutral protocol channel (Cogitor IoT protocol v1).
///
/// Each channel has one mnemonic (see channelPath()). MQTT maps it to a topic
/// (`v1/me/t`, or full `iot/v1/.../up/telemetry/data`); CoAP maps it to a
/// resource path (`/v1/t`). Uplink channels are device → platform, downlink
/// channels are platform → device.
enum class Channel : uint8_t {
    // ── Uplink ──────────────────────────────────────────────────────────
    Status,            ///< s       presence (MQTT LWT only)
    Telemetry,         ///< t
    Events,            ///< e
    AttrReport,        ///< a
    AttrRequest,       ///< a/req
    RpcResponse,       ///< r/res
    RpcClientRequest,  ///< r/creq
    NtpRequest,        ///< n/req
    OtaVersion,        ///< o/ver
    OtaQuery,          ///< o/q
    OtaProgress,       ///< o/p
    Logs,              ///< l

    // ── Downlink ────────────────────────────────────────────────────────
    AttrResponse,      ///< a/res
    AttrUpdate,        ///< a/upd
    RpcRequest,        ///< r/req
    RpcClientResponse, ///< r/cres
    NtpResponse,       ///< n/res
    OtaUpdate,         ///< o/upd
    OtaCancel,         ///< o/can
};

/// Channel mnemonic without transport prefix, e.g. `t`, `a/req`, `n/res`.
[[nodiscard]] constexpr std::string_view channelPath(Channel ch) {
    switch (ch) {
    case Channel::Status:            return "s";
    case Channel::Telemetry:         return "t";
    case Channel::Events:            return "e";
    case Channel::AttrReport:        return "a";
    case Channel::AttrRequest:       return "a/req";
    case Channel::RpcResponse:       return "r/res";
    case Channel::RpcClientRequest:  return "r/creq";
    case Channel::NtpRequest:        return "n/req";
    case Channel::OtaVersion:        return "o/ver";
    case Channel::OtaQuery:          return "o/q";
    case Channel::OtaProgress:       return "o/p";
    case Channel::Logs:              return "l";
    case Channel::AttrResponse:      return "a/res";
    case Channel::AttrUpdate:        return "a/upd";
    case Channel::RpcRequest:        return "r/req";
    case Channel::RpcClientResponse: return "r/cres";
    case Channel::NtpResponse:       return "n/res";
    case Channel::OtaUpdate:         return "o/upd";
    case Channel::OtaCancel:         return "o/can";
    }
    return "";
}

[[nodiscard]] constexpr bool isDownlink(Channel ch) {
    return static_cast<uint8_t>(ch) >= static_cast<uint8_t>(Channel::AttrResponse);
}

/// Emitted when the active transport has an established session
/// (MQTT CONNACK, CoAP DTLS session up). Downlink subscriptions are already
/// requested when this is emitted.
struct TransportConnected {
    embed::string<127> endpoint; ///< e.g. mqtts://host:8883 or coaps://host:5684
};
static_assert(embed::Message<TransportConnected>);

struct TransportDisconnected {
    uint8_t reason = 0;
};
static_assert(embed::Message<TransportDisconnected>);

/// Downlink message from the platform, already mapped to a channel.
/// `payload` is a heap blob — single Slot (IotService) must free or transfer.
struct TransportMessage {
    Channel channel = Channel::RpcRequest;
    embed::payload_ref payload;
};
static_assert(embed::Message<TransportMessage>);

/// Abstract device ↔ platform transport. Exactly one is active per device
/// (MQTT or CoAP); IotService uses it through this interface only.
///
/// Implementations emit signals through the embed event loop (async),
/// like every other service in the framework.
class IotTransport {
public:
    virtual ~IotTransport() = default;

    /// Short name for logs and reported.transport, e.g. "mqtt", "coap".
    [[nodiscard]] virtual const char* name() const = 0;

    virtual void start() = 0;
    virtual void stop() = 0;

    [[nodiscard]] virtual bool isConnected() const = 0;

    /// Send a JSON uplink on `ch`. Returns >= 0 when accepted, -1 on failure.
    /// `retain` is MQTT-only and ignored by other transports.
    virtual int send(Channel ch, std::string_view json, int qos, bool retain) = 0;

    embed::Signal<TransportConnected> onConnected;
    embed::Signal<TransportDisconnected> onDisconnected;
    embed::Signal<TransportMessage> onMessage;
};

} // namespace cogitor::iot
