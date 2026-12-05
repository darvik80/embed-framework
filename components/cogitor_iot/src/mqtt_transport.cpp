#include "cogitor_iot/mqtt_transport.hpp"

#include "embed/registry.hpp"
#include "esp_log.h"

namespace cogitor::iot {

static const char* TAG = "MqttTransport";

MqttTransport::MqttTransport(const CogitorCredentials& credentials)
    : credentials_(&credentials)
    , topics_(credentials.productId(), credentials.deviceId(), credentials.topicStyle())
{}

void MqttTransport::start()
{
    mqtt_ = embed::ServiceRegistry::instance().getService<embed::MqttService>();
    if (!mqtt_) {
        ESP_LOGE(TAG, "MqttService not found in registry");
        return;
    }
    mqttConnectedSlot_.connect(mqtt_->onConnected);
    mqttDisconnectedSlot_.connect(mqtt_->onDisconnected);
    mqttMessageSlot_.connect(mqtt_->onMessage);
}

void MqttTransport::stop()
{
    mqttConnectedSlot_.disconnect();
    mqttDisconnectedSlot_.disconnect();
    mqttMessageSlot_.disconnect();
    unsubscribeDownstream();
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
    const std::string filter = topics_.downstreamSubscribe();
    mqtt_->subscribe(filter.c_str(), 1);
    subscribed_ = true;
    ESP_LOGI(TAG, "Subscribed: %s", filter.c_str());
}

void MqttTransport::unsubscribeDownstream()
{
    if (!mqtt_ || !subscribed_) return;
    const std::string filter = topics_.downstreamSubscribe();
    mqtt_->unsubscribe(filter.c_str());
    subscribed_ = false;
}

void MqttTransport::onMqttConnected(const embed::MqttConnected& msg, void* ctx)
{
    auto* self = static_cast<MqttTransport*>(ctx);
    ESP_LOGI(TAG, "MQTT connected — subscribing downstream");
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
    if (!self->classify(std::string_view(msg.topic.c_str(), msg.topic.size()), ch)) {
        return;
    }
    TransportMessage out{};
    out.channel = ch;
    out.payload.assign(msg.payload.c_str(), msg.payload.size());
    self->onMessage.emit(out);
}

} // namespace cogitor::iot
