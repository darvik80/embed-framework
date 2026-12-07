#include "cogitor_iot/coap_transport.hpp"

#include "esp_log.h"

#include <sys/time.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace cogitor::iot {

namespace {

const char* TAG = "coap.tx";

constexpr uint16_t kJsonContentFormat = 50;   // application/json (spec §4.1)
constexpr time_t kMinSyncedEpoch = 1704067200; // 2024-01-01: earlier means clock not synced

/// Platform CoAP Observe resources (docs/en/18-coap.md + internal/coap/server.go).
/// MQTT-style mnemonics (r/req, a/res, …) are NOT registered by the server.
struct CoapObserve {
    Channel channel;
    const char* path; ///< without leading slash, e.g. "v1/r/cmd"
};

constexpr CoapObserve kObserves[] = {
    {Channel::RpcRequest, "v1/r/cmd"},
    {Channel::AttrUpdate, "v1/a/upd"},
    {Channel::OtaUpdate, "v1/o/upd"},
    // v1/n/res is MQTT-only — CoAP NTP is the POST /v1/ntp response body (4.04 if Observed).
};

/// CoAP uplink path when it differs from MQTT channelPath().
[[nodiscard]] const char* coapUplinkPath(Channel ch)
{
    switch (ch) {
    case Channel::NtpRequest:  return "v1/ntp";    // platform: GET/POST /v1/ntp
    case Channel::OtaProgress: return "v1/o/prog"; // platform: POST /v1/o/prog (not o/p)
    default:                   return nullptr;
    }
}

} // namespace

CoapTransport::CoapTransport(const CogitorCredentials& credentials)
    : credentials_(&credentials)
{}

CoapTransport::~CoapTransport()
{
    stop();
}

void CoapTransport::start()
{
    if (client_) return;
    if (!credentials_->hasDtlsPsk()) {
        ESP_LOGE(TAG, "no DTLS-PSK in credentials — CoAP transport disabled");
        return;
    }

    const std::string_view host = credentials_->coapHost().empty()
                                      ? credentials_->host()
                                      : credentials_->coapHost();
    embed::coap::ClientConfig cfg{};
    cfg.host = host;
    cfg.port = credentials_->coapPort();
    cfg.pskIdentity = credentials_->username();   // "{product}.{device}"
    cfg.psk = credentials_->dtlsPsk();

    client_ = std::make_unique<embed::coap::Client>(cfg);
    for (const CoapObserve& obs : kObserves) {
        client_->observe(obs.path);
    }

    stateSlot_.connect(client_->onState);
    notificationSlot_.connect(client_->onNotification);

    ESP_LOGD(TAG, "coaps://%.*s:%u id=%s obs=%u",
             static_cast<int>(host.size()), host.data(),
             static_cast<unsigned>(cfg.port), credentials_->username(),
             static_cast<unsigned>(sizeof(kObserves) / sizeof(kObserves[0])));
    client_->start();

    esp_timer_create_args_t args{};
    args.callback = &CoapTransport::onHeartbeatTimer;
    args.arg = this;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name = "coap_heartbeat";
    if (esp_timer_create(&args, &heartbeatTimer_) == ESP_OK) {
        esp_timer_start_periodic(heartbeatTimer_, kHeartbeatPeriodUs);
    } else {
        ESP_LOGE(TAG, "heartbeat timer create failed");
    }
}

void CoapTransport::stop()
{
    if (heartbeatTimer_) {
        esp_timer_stop(heartbeatTimer_);
        esp_timer_delete(heartbeatTimer_);
        heartbeatTimer_ = nullptr;
    }
    stateSlot_.disconnect();
    notificationSlot_.disconnect();
    client_.reset();
}

bool CoapTransport::isConnected() const
{
    return client_ && client_->isConnected();
}

int CoapTransport::send(Channel ch, std::string_view json, int /*qos*/, bool /*retain*/)
{
    if (!client_ || json.empty() || isDownlink(ch)) return -1;

    std::string path;
    if (const char* overridePath = coapUplinkPath(ch)) {
        path = overridePath;
    } else {
        path = "v1/";
        path += channelPath(ch);
    }
    const bool urgent = (ch == Channel::RpcResponse);
    // Under set_led floods, drop non-RPC uplink rather than bury r/res.
    if (!urgent && client_->outboundQueued() >= 24) {
        return -1;
    }
    if (!client_->request(embed::coap::Method::Post, path, json, kJsonContentFormat, urgent)) {
        return -1;
    }
    return 0;
}

bool CoapTransport::classify(std::string_view resourcePath, Channel& out)
{
    // Accept with or without leading slash; Observe token maps to stored path "v1/…"
    std::string_view path = resourcePath;
    if (!path.empty() && path.front() == '/') {
        path.remove_prefix(1);
    }
    for (const CoapObserve& obs : kObserves) {
        if (path == obs.path) {
            out = obs.channel;
            return true;
        }
    }
    // Uplink POST replies (path echoed from the request PDU) + MQTT-style paths.
    if (path == "v1/ntp" || path == "ntp" || path == "v1/n/res" || path == "n/res") {
        out = Channel::NtpResponse;
        return true;
    }
    if (path == "v1/a/req" || path == "a/req") {
        out = Channel::AttrResponse;
        return true;
    }
    return false;
}

void CoapTransport::onClientState(const embed::coap::StateChanged& msg, void* ctx)
{
    auto* self = static_cast<CoapTransport*>(ctx);
    if (msg.connected) {
        const std::string_view host = self->credentials_->coapHost().empty()
                                          ? self->credentials_->host()
                                          : self->credentials_->coapHost();
        std::string endpoint = "coaps://";
        endpoint.append(host.data(), host.size());
        endpoint += ':';
        endpoint += std::to_string(self->credentials_->coapPort());

        TransportConnected out{};
        out.endpoint = endpoint.c_str();
        self->onConnected.emit(out);

        self->sendHeartbeat();
    } else {
        TransportDisconnected out{};
        out.reason = msg.reason;
        self->onDisconnected.emit(out);
    }
}

void CoapTransport::onClientNotification(const embed::coap::Notification& msg, void* ctx)
{
    auto* self = static_cast<CoapTransport*>(ctx);
    embed::payload_ref payload = msg.payload;
    const_cast<embed::coap::Notification&>(msg).payload = {};

    Channel ch{};
    if (!classify(std::string_view(msg.path.c_str(), msg.path.size()), ch)) {
        ESP_LOGD(TAG, "ignored notification on %s", msg.path.c_str());
        payload.free();
        return;
    }
    const auto view = payload.view();
    // Observe registration ACK from platform is 2.05 + "{}" (or empty). Not a downlink.
    if (payload.empty() || view == "{}" || view == "null") {
        ESP_LOGD(TAG, "observe ack on %s (%u bytes)", msg.path.c_str(),
                 static_cast<unsigned>(payload.len));
        payload.free();
        return;
    }
    // Plain-text CoAP errors that slipped through (legacy / mis-routed paths).
    if (view == "not found" || view == "Not Found") {
        ESP_LOGD(TAG, "ignore not-found on %s", msg.path.c_str());
        payload.free();
        return;
    }
    TransportMessage out{};
    out.channel = ch;
    out.payload = payload;
    if (!self->onMessage.emit(out)) {
        out.payload.free();
    }
}

void CoapTransport::onHeartbeatTimer(void* arg)
{
    static_cast<CoapTransport*>(arg)->sendHeartbeat();
}

void CoapTransport::sendHeartbeat()
{
    if (!isConnected()) return;

    timeval tv{};
    gettimeofday(&tv, nullptr);

    char buf[96] = {};
    int n = 0;
    const unsigned long seq = static_cast<unsigned long>(++heartbeatSeq_);
    if (tv.tv_sec >= kMinSyncedEpoch) {
        const long long ms = static_cast<long long>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
        n = std::snprintf(buf, sizeof(buf), R"({"id":"%lu","online":true,"ts":%lld})", seq, ms);
    } else {
        n = std::snprintf(buf, sizeof(buf), R"({"id":"%lu","online":true})", seq);
    }
    if (n <= 0) return;
    send(Channel::Status, std::string_view(buf, static_cast<size_t>(n)), 0, false);
}

} // namespace cogitor::iot
