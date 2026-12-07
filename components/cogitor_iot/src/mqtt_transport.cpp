#include "cogitor_iot/mqtt_transport.hpp"

#include "embed/registry.hpp"
#include "esp_log.h"

namespace cogitor::iot {

static const char* TAG = "mqtt.tx";

MqttTransport::MqttTransport(const CogitorCredentials& credentials)
    : credentials_(&credentials)
    , topics_(credentials.productId(), credentials.deviceId(), credentials.topicStyle())
{}

void MqttTransport::start()
{
    mqtt_ = embed::ServiceRegistry::instance().getService<embed::MqttService>();
    if (!mqtt_) {
        ESP_LOGE(TAG, "mqtt missing");
        return;
    }
    mqttConnectedSlot_.connect(mqtt_->onConnected);
    mqttDisconnectedSlot_.connect(mqtt_->onDisconnected);
    mqttMessageSlot_.connect(mqtt_->onMessage);
    mqtt_->setBrokerEnabled(true);
    if (mqtt_->isConnected()) {
        subscribeDownstream();
        TransportConnected out{};
        out.endpoint = credentials_->brokerUri();
        onConnected.emit(out);
    }
}

void MqttTransport::stop()
{
    unsubscribeDownstream();
    mqttConnectedSlot_.disconnect();
    mqttDisconnectedSlot_.disconnect();
    mqttMessageSlot_.disconnect();
    if (mqtt_) {
        mqtt_->setBrokerEnabled(false);
    }
    mqtt_ = nullptr;
}

bool MqttTransport::isConnected() const
{
    return mqtt_ && mqtt_->isConnected();
}

int MqttTransport::send(Channel ch, std::string_view json, int qos, bool retain)
{
    if (!mqtt_ || json.empty() || isDownlink(ch)) return -1;
    if (!mqtt_->isConnected()) {
        ESP_LOGW(TAG, "publish: MQTT not connected (%.*s)",
                 static_cast<int>(channelPath(ch).size()), channelPath(ch).data());
        return -1;
    }
    const std::string topic = topicFor(ch);
    if (topic.empty()) return -1;
    return mqtt_->publish(topic.c_str(), json.data(), static_cast<int>(json.size()), qos, retain);
}

std::string MqttTransport::topicFor(Channel ch) const
{
    switch (ch) {
    case Channel::Status:            return topics_.statusPublish();
    case Channel::Telemetry:         return topics_.telemetryPublish();
    case Channel::Events:            return topics_.eventsPost();
    case Channel::AttrReport:        return topics_.attributesReport();
    case Channel::AttrRequest:       return topics_.attributesRequest();
    case Channel::RpcResponse:       return topics_.rpcResponse();
    case Channel::RpcClientRequest:  return topics_.rpcClientRequest();
    case Channel::NtpRequest:        return topics_.ntpRequest();
    case Channel::OtaVersion:        return topics_.otaVersion();
    case Channel::OtaQuery:          return topics_.otaQuery();
    case Channel::OtaProgress:       return topics_.otaProgress();
    case Channel::Logs:              return topics_.logsReport();
    default:                         return {};
    }
}

bool MqttTransport::classify(std::string_view topic, Channel& out) const
{
    // Short-style `v1/#` also delivers device uplinks — ignore them.
    if (Topics::isUplink(topic)) return false;

    if (Topics::isRpcRequest(topic))        { out = Channel::RpcRequest;   return true; }
    if (Topics::isAttributeResponse(topic)) { out = Channel::AttrResponse; return true; }
    if (Topics::isAttributeUpdate(topic))   { out = Channel::AttrUpdate;   return true; }
    if (Topics::isNtpResponse(topic))       { out = Channel::NtpResponse;  return true; }
    if (Topics::isOtaUpdate(topic))         { out = Channel::OtaUpdate;    return true; }
    if (Topics::isOtaCancel(topic))         { out = Channel::OtaCancel;    return true; }
    return false;
}

void MqttTransport::subscribeDownstream()
{
    if (!mqtt_) return;
    // Broker ACL rejects short wildcards (`v1/me/#` → MQTT5 0x87) but allows
    // exact `v1/me/...` leaves and full `iot/v1/{p}/{d}/down/#`.
    const std::string fullDown = std::string("iot/v1/") +
        std::string(credentials_->productId()) + "/" +
        std::string(credentials_->deviceId()) + "/down/#";
    const std::string filters[] = {
        topics_.rpcRequestSubscribe(),
        topics_.attributesResponseSubscribe(),
        topics_.attributesUpdateSubscribe(),
        topics_.ntpResponseSubscribe(),
        topics_.otaUpdateSubscribe(),
        topics_.otaCancelSubscribe(),
        topics_.rpcClientResponseSubscribe(),
        fullDown,
    };
    bool any = false;
    for (const auto& filter : filters) {
        if (filter.empty()) {
            continue;
        }
        const int msgId = mqtt_->subscribe(filter.c_str(), 1);
        if (msgId < 0) {
            ESP_LOGW(TAG, "subscribe enqueue failed: %s", filter.c_str());
            continue;
        }
        any = true;
        ESP_LOGD(TAG, "sub %s id=%d", filter.c_str(), msgId);
    }
    subscribed_ = any;
}

void MqttTransport::unsubscribeDownstream()
{
    if (!mqtt_ || !subscribed_) return;
    const std::string fullDown = std::string("iot/v1/") +
        std::string(credentials_->productId()) + "/" +
        std::string(credentials_->deviceId()) + "/down/#";
    const std::string filters[] = {
        topics_.rpcRequestSubscribe(),
        topics_.attributesResponseSubscribe(),
        topics_.attributesUpdateSubscribe(),
        topics_.ntpResponseSubscribe(),
        topics_.otaUpdateSubscribe(),
        topics_.otaCancelSubscribe(),
        topics_.rpcClientResponseSubscribe(),
        fullDown,
    };
    for (const auto& filter : filters) {
        if (!filter.empty()) {
            mqtt_->unsubscribe(filter.c_str());
        }
    }
    subscribed_ = false;
}

void MqttTransport::onMqttConnected(const embed::MqttConnected& msg, void* ctx)
{
    auto* self = static_cast<MqttTransport*>(ctx);
    ESP_LOGD(TAG, "session up -> subscribe");
    self->subscribeDownstream();

    TransportConnected out{};
    out.endpoint = msg.brokerUri.c_str();
    self->onConnected.emit(out);
}

void MqttTransport::onMqttDisconnected(const embed::MqttDisconnected& msg, void* ctx)
{
    auto* self = static_cast<MqttTransport*>(ctx);
    ESP_LOGW(TAG, "MQTT disconnected");
    self->subscribed_ = false;

    TransportDisconnected out{};
    out.reason = msg.reason;
    self->onDisconnected.emit(out);
}

void MqttTransport::onMqttMessage(const embed::MqttMessageReceived& msg, void* ctx)
{
    auto* self = static_cast<MqttTransport*>(ctx);
    Channel ch{};
    // Take ownership of the blob from the Signal copy (single consumer path).
    embed::payload_ref payload = msg.payload;
    const_cast<embed::MqttMessageReceived&>(msg).payload = {};
    if (!self->classify(std::string_view(msg.topic.c_str(), msg.topic.size()), ch)) {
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

} // namespace cogitor::iot
