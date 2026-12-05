#include "embed_coap/coap_client.hpp"

#include "coap3/coap.h"

#include "esp_log.h"
#include "esp_timer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#include <netdb.h>
#include <sys/socket.h>

namespace embed::coap {

namespace {

const char* TAG = "EmbedCoap";

constexpr size_t kPathMax = 48;
constexpr size_t kQueueDepth = 8;
constexpr uint32_t kTickMs = 20;
constexpr uint32_t kTaskStackBytes = 10 * 1024;
constexpr UBaseType_t kTaskPriority = 5;

uint64_t nowMs()
{
    return static_cast<uint64_t>(esp_timer_get_time() / 1000);
}

/// Add a CoAP Uri-Path for each non-empty '/' separated segment.
void addPath(coap_pdu_t* pdu, std::string_view path)
{
    size_t start = 0;
    while (start < path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string_view::npos) end = path.size();
        if (end > start) {
            coap_add_option(pdu, COAP_OPTION_URI_PATH, end - start,
                            reinterpret_cast<const uint8_t*>(path.data() + start));
        }
        start = end + 1;
    }
}

/// Add a CoAP uint option in its shortest big-endian form (RFC 7252 §3.2).
void addUintOption(coap_pdu_t* pdu, uint16_t number, uint32_t value)
{
    uint8_t buf[4] = {};
    size_t n = 0;
    for (uint32_t t = value; t; t >>= 8) ++n;
    for (size_t i = 0; i < n; ++i) {
        buf[i] = static_cast<uint8_t>(value >> (8 * (n - 1 - i)));
    }
    coap_add_option(pdu, number, n, buf);
}

} // namespace

struct Client::Outgoing {
    Method method = Method::Post;
    uint16_t contentFormat = 0;
    char path[kPathMax] = {};
    uint8_t* body = nullptr;   ///< owned until handed to libcoap (then nulled)
    size_t bodyLen = 0;

    ~Outgoing() { delete[] body; }
};

/// libcoap C callbacks. Friend of Client; they only forward to Client members.
struct CoapCallbacks {
    static Client* clientOf(const coap_session_t* session)
    {
        return static_cast<Client*>(coap_session_get_app_data(session));
    }

    static int onEvent(coap_session_t* session, const coap_event_t event)
    {
        Client* self = clientOf(session);
        if (!self || session != self->session_) return 0;

        switch (event) {
        case COAP_EVENT_DTLS_CONNECTED:
            self->established_ = true;
            break;
        case COAP_EVENT_DTLS_ERROR:
        case COAP_EVENT_SESSION_FAILED:
        case COAP_EVENT_SESSION_CLOSED:
            self->dead_ = true;
            break;
        default:
            break;
        }
        return 0;
    }

    static coap_response_t onResponse(coap_session_t* session,
                                      const coap_pdu_t* /*sent*/,
                                      const coap_pdu_t* received,
                                      const coap_mid_t /*mid*/)
    {
        Client* self = clientOf(session);
        if (!self || !received) return COAP_RESPONSE_OK;

        // Observe notifications reuse the 1-byte token we set to the observe index.
        const coap_bin_const_t token = coap_pdu_get_token(received);
        if (token.length != 1 || token.s[0] >= self->observeCount_) {
            ESP_LOGD(TAG, "response code=%u (not an observe notification)",
                     static_cast<unsigned>(coap_pdu_get_code(received)));
            return COAP_RESPONSE_OK;
        }

        const unsigned code = static_cast<unsigned>(coap_pdu_get_code(received));
        // Drop 4.xx/5.xx (e.g. 4.04 Not Found on unknown Observe paths) — those are
        // not downlink payloads. Only success class 2.xx continues.
        if (code < 64 || code >= 96) { // 2.00=64 .. 2.31=95
            ESP_LOGD(TAG, "observe %s ignored code=%u.%02u",
                     self->observe_[token.s[0]].c_str(), code >> 5, code & 0x1f);
            return COAP_RESPONSE_OK;
        }

        Notification note{};
        note.path = self->observe_[token.s[0]].c_str();
        note.code = static_cast<uint8_t>(code);

        size_t len = 0;
        const uint8_t* data = nullptr;
        if (coap_get_data(received, &len, &data) && data && len > 0) {
            note.payload.assign(reinterpret_cast<const char*>(data), len);
        }
        // Registration ACK is often 2.05 + "{}" — still emit; transport filters empty.
        self->onNotification.emit(note);
        return COAP_RESPONSE_OK;
    }

    static void releaseBody(coap_session_t* /*session*/, void* appPtr)
    {
        delete[] static_cast<uint8_t*>(appPtr);
    }
};

// ── Client ──────────────────────────────────────────────────────────────

Client::Client(const ClientConfig& config)
    : host_(config.host)
    , port_(config.port)
    , identity_(config.pskIdentity)
    , psk_(config.psk)
    , pingIntervalMs_(config.pingIntervalMs)
    , handshakeTimeoutMs_(config.handshakeTimeoutMs)
    , reconnectMinMs_(config.reconnectMinMs ? config.reconnectMinMs : 1000)
    , reconnectMaxMs_(std::max(config.reconnectMaxMs, config.reconnectMinMs ? config.reconnectMinMs : 1000u))
{
    backoffMs_ = reconnectMinMs_;
}

Client::~Client()
{
    stop();
    if (queue_) {
        Outgoing* item = nullptr;
        while (xQueueReceive(queue_, &item, 0) == pdTRUE) {
            delete item;
        }
        vQueueDelete(queue_);
        queue_ = nullptr;
    }
}

bool Client::observe(std::string_view path)
{
    if (task_ || observeCount_ >= kMaxObserve || path.empty() || path.size() >= 64) {
        return false;
    }
    observe_[observeCount_] = std::string(path);
    ++observeCount_;
    return true;
}

bool Client::start()
{
    if (task_) return true;

    static bool libcoapStarted = false;
    if (!libcoapStarted) {
        coap_startup();
        coap_set_log_level(COAP_LOG_WARN);
        libcoapStarted = true;
    }

    if (!queue_) {
        queue_ = xQueueCreate(kQueueDepth, sizeof(Outgoing*));
        if (!queue_) return false;
    }

    stop_ = false;
    running_ = true;
    if (xTaskCreate(&Client::taskEntry, "embed_coap", kTaskStackBytes, this,
                    kTaskPriority, &task_) != pdPASS) {
        ESP_LOGE(TAG, "failed to create client task");
        running_ = false;
        task_ = nullptr;
        return false;
    }
    return true;
}

void Client::stop()
{
    stop_ = true;
    // The task closes the session and exits; wait briefly so the destructor is safe.
    for (int i = 0; i < 100 && running_; ++i) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    task_ = nullptr;
}

bool Client::request(Method method, std::string_view path, std::string_view body,
                     uint16_t contentFormat)
{
    if (!queue_ || !connected_ || path.size() >= kPathMax) return false;

    std::unique_ptr<Outgoing> item(new Outgoing());
    item->method = method;
    item->contentFormat = contentFormat;
    std::memcpy(item->path, path.data(), path.size());
    item->path[path.size()] = '\0';
    if (!body.empty()) {
        item->body = new uint8_t[body.size()];
        std::memcpy(item->body, body.data(), body.size());
        item->bodyLen = body.size();
    }

    Outgoing* raw = item.get();
    if (xQueueSend(queue_, &raw, 0) != pdTRUE) {
        return false;   // unique_ptr frees the item
    }
    item.release();
    return true;
}

void Client::taskEntry(void* arg)
{
    auto* self = static_cast<Client*>(arg);
    self->run();
    self->running_ = false;
    vTaskDelete(nullptr);
}

void Client::run()
{
    ctx_ = coap_new_context(nullptr);
    if (!ctx_) {
        ESP_LOGE(TAG, "coap_new_context failed");
        return;
    }
    coap_context_set_app_data(ctx_, this);
    coap_context_set_block_mode(ctx_, COAP_BLOCK_USE_LIBCOAP | COAP_BLOCK_SINGLE_BODY);
    coap_register_event_handler(ctx_, &CoapCallbacks::onEvent);
    coap_register_response_handler(ctx_, &CoapCallbacks::onResponse);

    nextConnectMs_ = nowMs();
    ESP_LOGI(TAG, "client task up, observe=%u", static_cast<unsigned>(observeCount_));

    while (!stop_) {
        const uint64_t now = nowMs();

        if (session_ && dead_) {
            teardownSession(now, 2);
        }
        if (!session_ && now >= nextConnectMs_) {
            beginConnect(now);
        }
        if (session_ && !connected_ && established_) {
            onEstablished(now);
        }
        if (session_ && !connected_ && now - connectStartMs_ > handshakeTimeoutMs_) {
            ESP_LOGW(TAG, "DTLS handshake timeout");
            teardownSession(now, 1);
        }
        if (session_ && connected_ && now - lastPingMs_ >= pingIntervalMs_) {
            coap_session_send_ping(session_);
            lastPingMs_ = now;
        }

        if (connected_) {
            progressObservations(now);
        }
        drainQueue();
        coap_io_process(ctx_, kTickMs);
    }

    if (session_) {
        teardownSession(nowMs(), 3);
    }
    Outgoing* item = nullptr;
    while (queue_ && xQueueReceive(queue_, &item, 0) == pdTRUE) {
        delete item;
    }
    coap_free_context(ctx_);
    ctx_ = nullptr;
    ESP_LOGI(TAG, "client task stopped");
}

void Client::beginConnect(uint64_t now)
{
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    char portStr[6] = {};
    std::snprintf(portStr, sizeof(portStr), "%u", static_cast<unsigned>(port_));

    addrinfo* res = nullptr;
    if (getaddrinfo(host_.c_str(), portStr, &hints, &res) != 0 || !res) {
        ESP_LOGW(TAG, "resolve %s failed", host_.c_str());
        scheduleRetry(now);
        return;
    }

    coap_address_t dst;
    coap_address_init(&dst);
    dst.size = static_cast<socklen_t>(res->ai_addrlen);
    std::memcpy(&dst.addr, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);

    coap_dtls_cpsk_t setup{};
    setup.version = COAP_DTLS_CPSK_SETUP_VERSION;
    setup.psk_info.identity.s = reinterpret_cast<const uint8_t*>(identity_.data());
    setup.psk_info.identity.length = identity_.size();
    setup.psk_info.key.s = psk_.data();
    setup.psk_info.key.length = psk_.size();

    session_ = coap_new_client_session_psk2(ctx_, nullptr, &dst, COAP_PROTO_DTLS, &setup);
    if (!session_) {
        ESP_LOGW(TAG, "coap_new_client_session_psk2 failed");
        scheduleRetry(now);
        return;
    }
    coap_session_set_app_data(session_, this);
    connectStartMs_ = now;
    established_ = false;
    dead_ = false;
    ESP_LOGI(TAG, "DTLS-PSK handshake → %s:%u", host_.c_str(), static_cast<unsigned>(port_));
}

void Client::onEstablished(uint64_t now)
{
    connected_ = true;
    backoffMs_ = reconnectMinMs_;
    lastPingMs_ = now;
    ESP_LOGI(TAG, "CoAP session up (%s:%u)", host_.c_str(), static_cast<unsigned>(port_));

    observeNext_ = 0;
    nextObserveMs_ = now;
    subscribeObservations();

    StateChanged st{};
    st.connected = true;
    onState.emit(st);
}

void Client::teardownSession(uint64_t now, uint8_t reason)
{
    const bool wasConnected = connected_;
    connected_ = false;
    established_ = false;
    dead_ = false;

    coap_session_t* session = session_;
    session_ = nullptr;   // clear first: libcoap may fire events during release
    if (session) {
        coap_session_release(session);
    }
    scheduleRetry(now);

    if (wasConnected) {
        ESP_LOGW(TAG, "CoAP session down (reason=%u), retry in %lu ms",
                 static_cast<unsigned>(reason), static_cast<unsigned long>(backoffMs_));
        StateChanged st{};
        st.connected = false;
        st.reason = reason;
        onState.emit(st);
    }
}

void Client::scheduleRetry(uint64_t now)
{
    nextConnectMs_ = now + backoffMs_;
    backoffMs_ = std::min(backoffMs_ * 2, reconnectMaxMs_);
}

void Client::subscribeObservations()
{
    // Actual CON Observe PDUs are paced in progressObservations() — flooding all
    // at once with NSTART=1 leaves only the first few registered on the broker.
    observeNext_ = 0;
    nextObserveMs_ = 0;
}

void Client::progressObservations(uint64_t now)
{
    if (!session_ || observeNext_ >= observeCount_ || now < nextObserveMs_) {
        return;
    }

    static const uint8_t kEmpty[1] = {0}; // Observe=0 register
    const size_t i = observeNext_;
    coap_pdu_t* pdu = coap_new_pdu(COAP_MESSAGE_CON, COAP_REQUEST_CODE_GET, session_);
    if (!pdu) {
        ESP_LOGW(TAG, "observe: pdu alloc failed (%s)", observe_[i].c_str());
        nextObserveMs_ = now + 200;
        return;
    }
    const uint8_t token = static_cast<uint8_t>(i);
    coap_add_token(pdu, 1, &token);
    addPath(pdu, observe_[i]);
    coap_add_option(pdu, COAP_OPTION_OBSERVE, 0, kEmpty);
    if (coap_send(session_, pdu) == COAP_INVALID_MID) {
        ESP_LOGW(TAG, "observe send failed (%s)", observe_[i].c_str());
        nextObserveMs_ = now + 200;
        return;
    }
    ESP_LOGI(TAG, "observe %u/%u %s", static_cast<unsigned>(i + 1),
             static_cast<unsigned>(observeCount_), observe_[i].c_str());
    ++observeNext_;
    nextObserveMs_ = now + 500; // space CON observes for DTLS NSTART
}

void Client::drainQueue()
{
    Outgoing* item = nullptr;
    while (queue_ && xQueueReceive(queue_, &item, 0) == pdTRUE) {
        if (connected_ && session_) {
            sendOutgoing(item);
        } else {
            delete item;   // not connected: drop (callers check isConnected())
        }
    }
}

void Client::sendOutgoing(Outgoing* item)
{
    std::unique_ptr<Outgoing> owner(item);

    const coap_pdu_code_t code = item->method == Method::Get   ? COAP_REQUEST_CODE_GET
                               : item->method == Method::Put   ? COAP_REQUEST_CODE_PUT
                                                               : COAP_REQUEST_CODE_POST;
    coap_pdu_t* pdu = coap_new_pdu(COAP_MESSAGE_CON, code, session_);
    if (!pdu) {
        ESP_LOGW(TAG, "pdu alloc failed (%s)", item->path);
        return;
    }

    // 2-byte token: distinct length from the 1-byte observe tokens.
    const uint8_t token[2] = {0xC0, static_cast<uint8_t>(uplinkToken_++ & 0xFF)};
    coap_add_token(pdu, sizeof(token), token);

    addPath(pdu, item->path);
    if (item->contentFormat) {
        addUintOption(pdu, COAP_OPTION_CONTENT_FORMAT, item->contentFormat);
    }

    if (item->bodyLen > 0) {
        uint8_t* body = item->body;
        item->body = nullptr;   // ownership passes to libcoap via releaseBody
        if (coap_add_data_large_request(session_, pdu, item->bodyLen, body,
                                        &CoapCallbacks::releaseBody, body) != 1) {
            ESP_LOGW(TAG, "add body failed (%s)", item->path);
            delete[] body;
            coap_delete_pdu(pdu);
            return;
        }
    }

    if (coap_send(session_, pdu) == COAP_INVALID_MID) {
        ESP_LOGW(TAG, "send failed (%s)", item->path);
    }
}

} // namespace embed::coap
