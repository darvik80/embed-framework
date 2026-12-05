#pragma once

#include "cogitor_iot/iot_transport.hpp"
#include "cogitor_iot/credentials.hpp"
#include "cogitor_iot/topics.hpp"

#include "embed/embed.hpp"
#include "embed_core/mqtt_service.hpp"

#include <string>
#include <string_view>

namespace cogitor::iot {

/// IotTransport over embed::MqttService (protocol v1, MQTT 3.1.1/5.0).
///
/// Requires embed::MqttService to be created in the registry before start().
/// On CONNACK: subscribes to the downstream wildcard, then emits
/// TransportConnected. Topic names come from Topics (short or full style).
class MqttTransport : public IotTransport {
public:
    explicit MqttTransport(const CogitorCredentials& credentials);

    [[nodiscard]] const char* name() const override { return "mqtt"; }

    void start() override;
    void stop() override;

    [[nodiscard]] bool isConnected() const override;
    int send(Channel ch, std::string_view json, int qos, bool retain) override;

    /// Map a downlink topic to a channel. False for uplink or unknown topics.
    [[nodiscard]] bool classify(std::string_view topic, Channel& out) const;

private:
    const CogitorCredentials* credentials_;
    Topics topics_;
    embed::MqttService* mqtt_ = nullptr;
    bool subscribed_ = false;

    embed::Slot<embed::MqttConnected> mqttConnectedSlot_{onMqttConnected, this};
    embed::Slot<embed::MqttDisconnected> mqttDisconnectedSlot_{onMqttDisconnected, this};
    embed::Slot<embed::MqttMessageReceived> mqttMessageSlot_{onMqttMessage, this};

    static void onMqttConnected(const embed::MqttConnected& msg, void* ctx);
    static void onMqttDisconnected(const embed::MqttDisconnected& msg, void* ctx);
    static void onMqttMessage(const embed::MqttMessageReceived& msg, void* ctx);

    [[nodiscard]] std::string topicFor(Channel ch) const;
    void subscribeDownstream();
    void unsubscribeDownstream();
};

} // namespace cogitor::iot
