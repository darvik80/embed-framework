#pragma once

#include "cogitor_iot/iot_transport.hpp"
#include "cogitor_iot/credentials.hpp"

#include "embed_coap/coap_client.hpp"

#include "esp_timer.h"

#include <cstdint>
#include <memory>
#include <string_view>

namespace cogitor::iot {

/// IotTransport over CoAP (RFC 7252) with DTLS-PSK (RFC 6347 / RFC 4279).
///
/// Mapping (platform CoAP docs / server.go — not identical to MQTT short topics):
///   - uplink `send(ch, json)` → CON POST; NTP=`/v1/ntp`, OTA progress=`/v1/o/prog`,
///     else `/v1/<channelPath(ch)>`, Content-Format 50
///   - downlink Observe: `/v1/r/cmd`, `/v1/a/upd`, `/v1/o/upd` only
///   - presence → `POST /v1/s` every 60 s, plus CoAP ping (embed_coap)
///
/// Requires credentials with a DTLS-PSK (`dtls_psk` / CONFIG_EMBED_COGITOR_IOT_DTLS_PSK).
/// Without a PSK the transport stays down and send() returns -1.
class CoapTransport : public IotTransport {
public:
    explicit CoapTransport(const CogitorCredentials& credentials);
    ~CoapTransport() override;

    [[nodiscard]] const char* name() const override { return "coap"; }

    void start() override;
    void stop() override;

    [[nodiscard]] bool isConnected() const override;
    int send(Channel ch, std::string_view json, int qos, bool retain) override;

    /// Map an observed resource path (`v1/a/res`) to a downlink channel.
    [[nodiscard]] static bool classify(std::string_view resourcePath, Channel& out);

    /// Heartbeat period (spec §4.4: 60 s default).
    static constexpr uint32_t kHeartbeatPeriodUs = 60'000'000;

private:
    const CogitorCredentials* credentials_;
    std::unique_ptr<embed::coap::Client> client_;
    esp_timer_handle_t heartbeatTimer_ = nullptr;
    uint32_t heartbeatSeq_ = 0;

    embed::Slot<embed::coap::StateChanged> stateSlot_{onClientState, this};
    embed::Slot<embed::coap::Notification> notificationSlot_{onClientNotification, this};

    static void onClientState(const embed::coap::StateChanged& msg, void* ctx);
    static void onClientNotification(const embed::coap::Notification& msg, void* ctx);
    static void onHeartbeatTimer(void* arg);

    void sendHeartbeat();
};

} // namespace cogitor::iot
