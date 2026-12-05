#include "cogitor_iot/credentials.hpp"

#include "esp_log.h"

#include <format>

extern "C" {
// EMBED_TXTFILES "certs/cogitor_ca.pem" -> NUL-terminated PEM in flash.
extern const uint8_t cogitor_ca_pem_start[] asm("_binary_cogitor_ca_pem_start");
extern const uint8_t cogitor_ca_pem_end[] asm("_binary_cogitor_ca_pem_end");
}

namespace cogitor::iot {

const char* CogitorCredentials::cert() const
{
    return reinterpret_cast<const char*>(cogitor_ca_pem_start);
}

size_t CogitorCredentials::certLen() const
{
    // Includes the NUL terminator: esp-mqtt expects length incl. '\0' for PEM.
    return static_cast<size_t>(cogitor_ca_pem_end - cogitor_ca_pem_start);
}

namespace {

int hexNibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

bool CogitorCredentials::setDtlsPsk(std::string_view hex)
{
    if (hex.empty()) {
        hasPsk_ = false;
        return true;
    }
    if (hex.size() != psk_.size() * 2) return false;
    std::array<uint8_t, 32> out{};
    for (size_t i = 0; i < out.size(); ++i) {
        const int hi = hexNibble(hex[2 * i]);
        const int lo = hexNibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    psk_ = out;
    hasPsk_ = true;
    return true;
}

void CogitorCredentials::setCoapEndpoint(std::string_view host, uint16_t port)
{
    coapHost_.assign(host.data(), host.size());
    coapPort_ = port ? port : 5684;
}

namespace {

constexpr size_t kIdMax = 63;
constexpr size_t kHostMax = 128;
constexpr size_t kUserMax = 256;
constexpr size_t kPassMax = 256;
constexpr size_t kTokenMax = 256;
constexpr size_t kUriMax = 196;

const char* TAG = "CogitorCreds";

std::string makeUri(std::string_view host, bool useTls, uint16_t port)
{
    if (port == 0) {
        port = useTls ? 8883 : 1883;
    }
    return std::format("{}://{}:{}", useTls ? "mqtts" : "mqtt", host, port);
}

bool idOk(std::string_view id)
{
    if (id.empty() || id.size() > kIdMax) {
        return false;
    }
    if (id.find('/') != std::string_view::npos) {
        return false;
    }
    const char c0 = id.front();
    if (!((c0 >= 'a' && c0 <= 'z') || (c0 >= 'A' && c0 <= 'Z') ||
          (c0 >= '0' && c0 <= '9'))) {
        return false;
    }
    return true;
}

bool hostOk(std::string_view host)
{
    return !host.empty() && host.size() < kHostMax &&
           host.find("://") == std::string_view::npos;
}

} // namespace

std::string CogitorCredentials::makeOfflineStatusJson(const char* reason)
{
    return std::format(R"({{"online":false,"ts":0,"reason":"{}"}})",
                       reason ? reason : "lwt");
}

CogitorCredentials::CogitorCredentials(std::string productId,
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
                                       bool accessTokenAuth)
    : productId_(std::move(productId))
    , deviceId_(std::move(deviceId))
    , username_(std::move(username))
    , password_(std::move(password))
    , clientId_(std::move(clientId))
    , uri_(std::move(uri))
    , host_(std::move(host))
    , willTopic_(std::move(willTopic))
    , willMessage_(std::move(willMessage))
    , style_(style)
    , useTls_(useTls)
    , accessTokenAuth_(accessTokenAuth)
{}

std::optional<CogitorCredentials> CogitorCredentials::build(
    std::string_view productId,
    std::string_view deviceId,
    std::string_view host,
    std::string_view username,
    std::string_view password,
    TopicStyle style,
    bool useTls,
    uint16_t port,
    bool accessTokenAuth)
{
    if (!idOk(productId) || !idOk(deviceId)) {
        ESP_LOGE(TAG, "Invalid product_id or device_id");
        return std::nullopt;
    }
    if (!hostOk(host)) {
        ESP_LOGE(TAG, "Invalid host");
        return std::nullopt;
    }
    if (username.empty() || username.size() >= kUserMax) {
        ESP_LOGE(TAG, "Invalid username/token");
        return std::nullopt;
    }
    if (password.size() >= kPassMax) {
        return std::nullopt;
    }

    std::string uri = makeUri(host, useTls, port);
    if (uri.size() >= kUriMax) {
        return std::nullopt;
    }

    std::string clientId = std::format("{}.{}", productId, deviceId);
    Topics topics(productId, deviceId, style);
    std::string willTopic = topics.statusPublish();
    std::string willMessage = makeOfflineStatusJson("lwt");

    return CogitorCredentials(std::string(productId),
                              std::string(deviceId),
                              std::string(username),
                              std::string(password),
                              std::move(clientId),
                              std::move(uri),
                              std::string(host),
                              std::move(willTopic),
                              std::move(willMessage),
                              style,
                              useTls,
                              accessTokenAuth);
}

std::optional<CogitorCredentials> CogitorCredentials::createAccessToken(
    std::string_view productId,
    std::string_view deviceId,
    std::string_view host,
    std::string_view accessToken,
    TopicStyle style,
    bool useTls,
    uint16_t port)
{
    if (accessToken.empty() || accessToken.size() >= kTokenMax) {
        ESP_LOGE(TAG, "Invalid access token");
        return std::nullopt;
    }
    // Username = {product}.{device} (readable in broker admin).
    // Password = access token (secret; hashed by RabbitMQ).
    std::string mqttUser = std::format("{}.{}", productId, deviceId);
    return build(productId, deviceId, host, mqttUser, accessToken, style,
                 useTls, port, true);
}

std::optional<CogitorCredentials> CogitorCredentials::createBasic(
    std::string_view productId,
    std::string_view deviceId,
    std::string_view host,
    std::string_view username,
    std::string_view password,
    TopicStyle style,
    bool useTls,
    uint16_t port)
{
    return build(productId, deviceId, host, username, password, style, useTls,
                 port, false);
}

} // namespace cogitor::iot
