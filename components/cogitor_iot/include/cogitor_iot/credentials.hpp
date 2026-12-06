#pragma once

#include "embed_mqtt/mqtt_credentials.hpp"
#include "cogitor_iot/topics.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace cogitor::iot {

/// MQTT credentials for Cogitor IoT Platform.
///
/// Primary auth: dashboard-issued **access token**
///   - MQTT username = `{product_id}.{device_id}` (same as client id)
///   - MQTT password = access token
///   - MQTT client id = `{product_id}.{device_id}`
///
/// Configures LWT on `up/status` / `v1/s` (retained offline JSON).
/// Lifetime: must outlive MqttService (typically static in app_main).
class CogitorCredentials : public embed::MqttCredentials {
public:
    CogitorCredentials() = default;

    /// Production path: token from dashboard device registration.
    static std::optional<CogitorCredentials> createAccessToken(
        std::string_view productId,
        std::string_view deviceId,
        std::string_view host,
        std::string_view accessToken,
        TopicStyle style = TopicStyle::Short,
        bool useTls = false,
        uint16_t port = 0);

    /// Lab / custom broker: explicit username + password.
    /// Prefer createAccessToken() for Cogitor platform devices.
    static std::optional<CogitorCredentials> createBasic(
        std::string_view productId,
        std::string_view deviceId,
        std::string_view host,
        std::string_view username,
        std::string_view password,
        TopicStyle style = TopicStyle::Short,
        bool useTls = false,
        uint16_t port = 0);

    const char* brokerUri() const override { return uri_.c_str(); }
    const char* clientId() const override { return clientId_.c_str(); }
    const char* username() const override { return username_.c_str(); }
    const char* password() const override { return password_.c_str(); }

    /// Platform CA (certs/cogitor_ca.pem, embedded). Used only for mqtts:// / wss://.
    const char* cert() const override;
    size_t certLen() const override;

    const char* willTopic() const override { return willTopic_.c_str(); }
    const char* willMessage() const override { return willMessage_.c_str(); }
    size_t willMessageLen() const override { return willMessage_.size(); }
    int willQos() const override { return 1; }
    bool willRetain() const override { return true; }

    [[nodiscard]] bool isValid() const {
        return !uri_.empty() && !productId_.empty() && !deviceId_.empty() &&
               !username_.empty();
    }

    [[nodiscard]] bool usesTls() const { return useTls_; }
    [[nodiscard]] bool usesAccessToken() const { return accessTokenAuth_; }
    [[nodiscard]] TopicStyle topicStyle() const { return style_; }
    [[nodiscard]] std::string_view productId() const { return productId_; }
    [[nodiscard]] std::string_view deviceId() const { return deviceId_; }
    [[nodiscard]] std::string_view host() const { return host_; }

    /// CoAP DTLS-PSK material. Hex string of 32 bytes (64 chars) from the platform
    /// `dtls.psk`. Returns false and leaves the object unchanged on bad input.
    bool setDtlsPsk(std::string_view hex);
    [[nodiscard]] bool hasDtlsPsk() const { return hasPsk_; }
    [[nodiscard]] const std::array<uint8_t, 32>& dtlsPsk() const { return psk_; }

    /// CoAP DTLS endpoint. Host defaults to the broker host, port to 5684.
    void setCoapEndpoint(std::string_view host, uint16_t port);
    [[nodiscard]] std::string_view coapHost() const { return coapHost_; }
    [[nodiscard]] uint16_t coapPort() const { return coapPort_; }

    [[nodiscard]] static std::string makeOfflineStatusJson(const char* reason = "lwt");

private:
    std::array<uint8_t, 32> psk_{};
    bool hasPsk_ = false;
    std::string coapHost_;
    uint16_t coapPort_ = 5684;

    std::string productId_;
    std::string deviceId_;
    std::string username_;
    std::string password_;
    std::string clientId_;
    std::string uri_;
    std::string host_;
    std::string willTopic_;
    std::string willMessage_;
    TopicStyle style_ = TopicStyle::Short;
    bool useTls_ = false;
    bool accessTokenAuth_ = false;

    CogitorCredentials(std::string productId,
                       std::string deviceId,
                       std::string username,
                       std::string password,
                       std::string clientId,
                       std::string uri,
                       std::string host,
                       std::string willTopic,
                       std::string willMessage,
                       TopicStyle style,
                       bool useTls,
                       bool accessTokenAuth);

    static std::optional<CogitorCredentials> build(std::string_view productId,
                                                   std::string_view deviceId,
                                                   std::string_view host,
                                                   std::string_view username,
                                                   std::string_view password,
                                                   TopicStyle style,
                                                   bool useTls,
                                                   uint16_t port,
                                                   bool accessTokenAuth);
};

} // namespace cogitor::iot
