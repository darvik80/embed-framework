#pragma once

#include "embed/embed.hpp"
#include "embed_applet/capability.hpp"
#include "cogitor_iot/iot_transport.hpp"
#include "cogitor_iot/telemetry.hpp"
#include "cogitor_iot/attributes.hpp"
#include "cogitor_iot/credentials.hpp"
#include "cogitor_iot/rpc_registry.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace cogitor::iot {

struct AttributeUpdate {
    embed::payload_ref payload; ///< caller/slot must free
};
static_assert(embed::Message<AttributeUpdate>);

struct AttributeResponse {
    embed::string<63> requestId;
    embed::payload_ref payload; ///< caller/slot must free
};
static_assert(embed::Message<AttributeResponse>);

struct NtpResponse {
    embed::string<63> requestId;
    int64_t deviceSendTime = 0;
    int64_t serverRecvTime = 0;
    int64_t serverSendTime = 0;
};
static_assert(embed::Message<NtpResponse>);

struct OtaUpdate {
    embed::payload_ref payload; ///< caller/slot must free
};
static_assert(embed::Message<OtaUpdate>);

struct OtaCancel {
    embed::payload_ref payload; ///< caller/slot must free
};
static_assert(embed::Message<OtaCancel>);

/// Protocol-level session events re-emitted by IotService. Distinct types from
/// TransportConnected/TransportDisconnected: embed::Signal<T> is keyed by type,
/// so re-emitting the transport's own type would loop back into the transport slot.
struct IotConnected {
    embed::string<127> endpoint;
};
static_assert(embed::Message<IotConnected>);

struct IotDisconnected {
    uint8_t reason = 0;
};
static_assert(embed::Message<IotDisconnected>);

/// Cogitor IoT device API (protocol v1) over an IotTransport.
///
/// The transport (MQTT today, CoAP later) owns the session and downlink
/// subscriptions. IotService only maps protocol operations to channels and
/// routes downlink messages to the signals below.
///
/// Presence: MQTT — platform detects online from the session, offline via LWT
/// (configured in CogitorCredentials). CoAP — heartbeat (not used yet).
/// Correlation for RPC / attributes / NTP uses JSON field `"id"`.
class IotService : public embed::Service, public embed::applet::Capability {
public:
    IotService(const CogitorCredentials& credentials,
               std::unique_ptr<IotTransport> transport);

    const char* serviceName() const override { return "Iot"; }

    void start() override;
    void stop() override;

    /// `iot` is always-on Core; enable/disable only gate its cloud features.
    embed::applet::State state() const override
    {
        return featuresRunning_ ? embed::applet::State::Running
                                : embed::applet::State::Stopped;
    }
    size_t ramBytes() const override { return featuresRunning_ ? 3072 : 0; }
    esp_err_t enable() override
    {
        enableFeatures();
        return ESP_OK;
    }
    void disable() override { disableFeatures(); }
    std::string configJson() const override { return featuresConfigJson(); }
    esp_err_t setConfig(std::string_view json) override
    {
        return setFeaturesConfig(json);
    }

    int publishTelemetry(std::string_view json, int qos = 1);
    int publishTelemetry(const TelemetryBuilder& builder, int qos = 1);
    int publishTelemetry(const TelemetryBatch& batch, int qos = 1);

    int publishEvents(std::string_view json, int qos = 1);

    int publishAttributes(std::string_view json, int qos = 1);
    int publishAttributes(const AttributeBuilder& builder, int qos = 1);

    int requestAttributes(const AttributeRequestBuilder& request, int qos = 1);
    int requestAttributes(const AttributeRequestBuilder& request,
                          std::string& outRequestId,
                          int qos = 1);

    int respondRpc(std::string_view requestId,
                   int code,
                   std::string_view message,
                   std::string_view dataJson = {},
                   int qos = 1);

    int requestNtp(std::string& outRequestId, int64_t deviceSendTimeMs, int qos = 1);

    int publishOtaVersion(std::string_view version, std::string_view module = "main", int qos = 1);
    int publishOtaQuery(std::string_view module = "main",
                        std::string_view version = {},
                        int qos = 1);
    int publishOtaProgress(std::string_view module, int step, std::string_view desc, int qos = 1);

    int publishLogs(std::string_view json, int qos = 0);

    [[nodiscard]] const CogitorCredentials& credentials() const { return *credentials_; }

    /// Active transport (MQTT or CoAP).
    [[nodiscard]] IotTransport& transport() { return *transport_; }
    [[nodiscard]] const IotTransport& transport() const { return *transport_; }
    [[nodiscard]] bool isConnected() const { return transport_ && transport_->isConnected(); }

    /// Feature gating for the `iot` capability (NTP/logs/metrics/OTA/attrs).
    void enableFeatures();
    void disableFeatures();
    [[nodiscard]] bool featuresRunning() const { return featuresRunning_; }
    [[nodiscard]] std::string featuresConfigJson() const;
    esp_err_t setFeaturesConfig(std::string_view json);

    /// Firmware RPC catalog. Register handlers here; `rpc-list` is built-in.
    [[nodiscard]] RpcRegistry& rpc() { return *rpc_; }
    [[nodiscard]] const RpcRegistry& rpc() const { return *rpc_; }

    /// Transport session up / down. Services that need "on connect" work
    /// (NTP, device attributes, OTA verify) connect here, not to a transport.
    embed::Signal<IotConnected> onConnected;
    embed::Signal<IotDisconnected> onDisconnected;

    embed::Signal<AttributeUpdate> onAttributeUpdate;
    embed::Signal<AttributeResponse> onAttributeResponse;
    embed::Signal<RpcRequest> onRpcRequest;
    embed::Signal<NtpResponse> onNtpResponse;
    embed::Signal<OtaUpdate> onOtaUpdate;
    embed::Signal<OtaCancel> onOtaCancel;

private:
    struct Features {
        bool ntpEnabled = true;
        bool logsEnabled = true;
        int logLevel = 2; // INFO
        bool metricsEnabled = true;
        uint32_t metricsPeriodS = 10;
        bool otaEnabled = true;
        bool attrsEnabled = true;
    };

    const CogitorCredentials* credentials_ = nullptr;
    std::unique_ptr<IotTransport> transport_;
    std::unique_ptr<RpcRegistry> rpc_;
    uint32_t nextRequestId_ = 1;
    Features features_{};
    bool featuresRunning_ = false;

    void loadFeaturesConfig();
    esp_err_t saveFeaturesConfig() const;
    void applyFeatures() const;
    static const char* levelName(int level);
    static bool parseLevel(std::string_view s, int& out);

    embed::Slot<TransportConnected> transportConnectedSlot_{onTransportConnected, this};
    embed::Slot<TransportDisconnected> transportDisconnectedSlot_{onTransportDisconnected, this};
    embed::Slot<TransportMessage> transportMessageSlot_{onTransportMessage, this};

    static void onTransportConnected(const TransportConnected& msg, void* ctx);
    static void onTransportDisconnected(const TransportDisconnected& msg, void* ctx);
    static void onTransportMessage(const TransportMessage& msg, void* ctx);

    void handleMessage(Channel ch, embed::payload_ref payload);

    std::string allocRequestId();
    int publishRaw(Channel ch, std::string_view json, int qos, bool retain = false);
};

} // namespace cogitor::iot
