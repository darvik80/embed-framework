#include "embed_coap/coap_client.hpp"
#include "embed/heap.hpp"

#include "coap3/coap.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#include <netdb.h>
#include <sys/socket.h>

namespace embed::coap {

namespace {

const char* TAG = "coap";

constexpr size_t kQueueDepth = 32; // set_led / RPC bursts on CoAP NSTART=1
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
    char path[Client::kPathMax] = {};
    uint8_t* body = nullptr;   ///< owned until handed to libcoap (then nulled)
    size_t bodyLen = 0;

    ~Outgoing()
    {
        embed::heap::free(body);
        body = nullptr;
    }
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
        // DTLS over UDP never emits SESSION_CLOSED/FAILED — close_notify lands here.
        case COAP_EVENT_DTLS_CLOSED:
        case COAP_EVENT_DTLS_ERROR:
        case COAP_EVENT_KEEPALIVE_FAILURE:
        case COAP_EVENT_SESSION_FAILED:
        case COAP_EVENT_SESSION_CLOSED:
        case COAP_EVENT_TCP_CLOSED:
        case COAP_EVENT_TCP_FAILED:
            ESP_LOGW(TAG, "session event 0x%x -> reconnect", static_cast<unsigned>(event));
            self->dead_ = true;
            break;
        default:
            break;
        }
        return 0;
    }

    static void onNack(coap_session_t* session, const coap_pdu_t* /*sent*/,
                       const coap_nack_reason_t reason, const coap_mid_t /*mid*/)
    {
        Client* self = clientOf(session);
        if (!self || session != self->session_) {
            return;
        }
        switch (reason) {
        case COAP_NACK_TOO_MANY_RETRIES:
        case COAP_NACK_NOT_DELIVERABLE:
        case COAP_NACK_TLS_FAILED:
        case COAP_NACK_TLS_LAYER_FAILED:
        case COAP_NACK_ICMP_ISSUE:
            ESP_LOGW(TAG, "nack reason=%d -> reconnect", static_cast<int>(reason));
            self->dead_ = true;
            break;
        default:
            ESP_LOGD(TAG, "nack reason=%d ignored", static_cast<int>(reason));
            break;
        }
    }

    static coap_response_t onResponse(coap_session_t* session,
                                      const coap_pdu_t* sent,
                                      const coap_pdu_t* received,
                                      const coap_mid_t /*mid*/)
    {
        Client* self = clientOf(session);
        if (!self || !received) return COAP_RESPONSE_OK;

        const unsigned code = static_cast<unsigned>(coap_pdu_get_code(received));
        const coap_bin_const_t token = coap_pdu_get_token(received);

        // Map Observe registration token (1-byte index) → path. Uplink uses 2-byte
        // tokens. Some stacks may echo a longer token that still starts with our
        // index — accept length>=1 when first byte is in range.
        int obsIdx = -1;
        if (token.length == 1 && token.s && token.s[0] < self->observeCount_) {
            obsIdx = token.s[0];
        }
        // Fallback: any response carrying an Observe option against an open session
        // is treated as notify on the first matching unsettled path (rare).
        coap_opt_iterator_t opt_iter{};
        const coap_opt_t* obsOpt =
            coap_check_option(const_cast<coap_pdu_t*>(received), COAP_OPTION_OBSERVE, &opt_iter);
        if (obsIdx < 0 && obsOpt && self->observeCount_ > 0) {
            for (size_t i = 0; i < self->observeCount_; ++i) {
                if (self->observeOk_[i]) {
                    obsIdx = static_cast<int>(i);
                    break;
                }
            }
            if (obsIdx < 0) {
                obsIdx = 0;
            }
            ESP_LOGW(TAG, "observe notify without our token (len=%u) — assume %s",
                     static_cast<unsigned>(token.length), self->observe_[obsIdx].c_str());
        }
        if (obsIdx < 0) {
            // Uplink CON reply (NTP, attr req, …). Prefer token→path map; fall
            // back to Uri-Path from `sent` when libcoap still holds the request.
            char pathBuf[Client::kPathMax] = {};
            bool havePath = false;
            if (token.length == 2 && token.s && token.s[0] == 0xC0) {
                const uint16_t key = static_cast<uint16_t>(
                    (static_cast<uint16_t>(token.s[0]) << 8) | token.s[1]);
                for (size_t i = 0; i < Client::kPendingUplink; ++i) {
                    if (self->pendingTok_[i] == key && self->pendingPath_[i][0]) {
                        std::snprintf(pathBuf, sizeof(pathBuf), "%s", self->pendingPath_[i]);
                        self->pendingPath_[i][0] = '\0';
                        self->pendingTok_[i] = 0;
                        havePath = true;
                        break;
                    }
                }
            }
            if (!havePath && sent) {
                coap_string_t* uri = coap_get_uri_path(sent);
                if (uri && uri->s && uri->length > 0) {
                    size_t off = (uri->s[0] == '/') ? 1u : 0u;
                    const size_t n = uri->length > off ? uri->length - off : 0;
                    if (n > 0 && n < sizeof(pathBuf)) {
                        std::memcpy(pathBuf, uri->s + off, n);
                        pathBuf[n] = '\0';
                        havePath = true;
                    }
                    coap_delete_string(uri);
                }
            }
            if (havePath && code >= 64 && code < 96) {
                Notification note{};
                note.path = pathBuf;
                note.code = static_cast<uint8_t>(code);
                size_t len = 0;
                const uint8_t* data = nullptr;
                if (coap_get_data(received, &len, &data) && data && len > 0) {
                    auto blob = embed::bytes::copyOf(data, len);
                    if (blob) {
                        note.payload = blob.release();
                    }
                }
                if (!note.payload.empty()) {
                    ESP_LOGD(TAG, "uplink reply %s code=%u.%02u payload=%u",
                             pathBuf, code >> 5, code & 0x1f,
                             static_cast<unsigned>(note.payload.len));
                    if (!self->onNotification.emit(note)) {
                        note.payload.free();
                    }
                } else {
                    ESP_LOGD(TAG, "uplink ack %s code=%u.%02u",
                             pathBuf, code >> 5, code & 0x1f);
                }
            } else {
                ESP_LOGD(TAG, "response code=%u token_len=%u path=%s",
                         code, static_cast<unsigned>(token.length),
                         havePath ? pathBuf : "-");
            }
            return COAP_RESPONSE_OK;
        }

        // Drop 4.xx/5.xx (e.g. 4.04 Not Found on unknown Observe paths).
        if (code < 64 || code >= 96) { // 2.00=64 .. 2.31=95
            ESP_LOGW(TAG, "observe %s failed code=%u.%02u — will retry",
                     self->observe_[obsIdx].c_str(), code >> 5, code & 0x1f);
            self->observeOk_[obsIdx] = false;
            self->observeRetryMs_ = nowMs() + 1000;
            return COAP_RESPONSE_OK;
        }

        self->observeOk_[obsIdx] = true;
        self->maybeEmitConnected(nowMs());

        Notification note{};
        note.path = self->observe_[obsIdx].c_str();
        note.code = static_cast<uint8_t>(code);

        size_t len = 0;
        const uint8_t* data = nullptr;
        if (coap_get_data(received, &len, &data) && data && len > 0) {
            auto blob = embed::bytes::copyOf(data, len);
            if (blob) {
                note.payload = blob.release();
            }
        }
        if (!note.payload.empty()) {
            const auto v = note.payload.view();
            if (v != "{}" && v != "null") {
                ESP_LOGD(TAG, "observe notify %s payload=%u",
                         self->observe_[obsIdx].c_str(),
                         static_cast<unsigned>(note.payload.len));
            }
        }
        // Registration ACK is often 2.05 + "{}" — still emit; transport filters empty.
        if (!self->onNotification.emit(note)) {
            note.payload.free();
        }
        return COAP_RESPONSE_OK;
    }

    static void releaseBody(coap_session_t* /*session*/, void* appPtr)
    {
        embed::heap::free(appPtr);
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
    flushQueue(queue_);
    flushQueue(urgentQueue_);
    queue_.reset();
    urgentQueue_.reset();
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
        queue_ = embed::Queue::create(kQueueDepth, sizeof(Outgoing*));
        if (!queue_) return false;
    }
    if (!urgentQueue_) {
        urgentQueue_ = embed::Queue::create(kQueueDepth, sizeof(Outgoing*));
        if (!urgentQueue_) return false;
    }

    stop_ = false;
    running_ = true;
    task_ = embed::Task::create(&Client::taskEntry, "embed_coap", kTaskStackBytes, this,
                                kTaskPriority);
    if (!task_) {
        ESP_LOGE(TAG, "failed to create client task");
        running_ = false;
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
    if (running_) {
        ESP_LOGW(TAG, "client task join timeout — force delete");
    }
    task_.reset();
}

bool Client::request(Method method, std::string_view path, std::string_view body,
                     uint16_t contentFormat, bool urgent)
{
    embed::Queue& q = urgent ? urgentQueue_ : queue_;
    if (!q || !connected_ || path.size() >= kPathMax) return false;

    Outgoing* created = embed::heap::construct<Outgoing>();
    if (!created) {
        return false;
    }
    struct OutgoingDeleter {
        void operator()(Outgoing* p) const { embed::heap::destroy(p); }
    };
    std::unique_ptr<Outgoing, OutgoingDeleter> item(created);
    item->method = method;
    item->contentFormat = contentFormat;
    std::memcpy(item->path, path.data(), path.size());
    item->path[path.size()] = '\0';
    if (!body.empty()) {
        item->body = static_cast<uint8_t*>(embed::heap::mallocPreferPsram(body.size()));
        if (!item->body) {
            return false;
        }
        std::memcpy(item->body, body.data(), body.size());
        item->bodyLen = body.size();
    }

    Outgoing* raw = item.get();
    if (q.send(&raw, 0) != pdTRUE) {
        return false;
    }
    item.release();
    return true;
}

size_t Client::outboundQueued() const
{
    size_t n = 0;
    n += queue_.waiting();
    n += urgentQueue_.waiting();
    return n;
}

void Client::flushQueue(embed::Queue& q)
{
    if (!q) {
        return;
    }
    Outgoing* item = nullptr;
    while (q.receive(&item, 0) == pdTRUE) {
        embed::heap::destroy(item);
    }
}

void Client::taskEntry(void* arg)
{
    auto* self = static_cast<Client*>(arg);
    self->run();
    self->running_ = false;
    // Owner joins in stop() and deletes via embed::Task.
    vTaskSuspend(nullptr);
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
    // Empty CON keepalive; COAP_EVENT_KEEPALIVE_FAILURE when peer goes silent.
    const unsigned keepAliveSec =
        std::max(1u, static_cast<unsigned>((pingIntervalMs_ + 999) / 1000));
    coap_context_set_keepalive(ctx_, keepAliveSec);
    coap_register_event_handler(ctx_, &CoapCallbacks::onEvent);
    coap_register_nack_handler(ctx_, &CoapCallbacks::onNack);
    coap_register_response_handler(ctx_, &CoapCallbacks::onResponse);

    nextConnectMs_ = nowMs();
    ESP_LOGD(TAG, "task up obs=%u ka=%us",
             static_cast<unsigned>(observeCount_), keepAliveSec);

    while (!stop_) {
        const uint64_t now = nowMs();

        if (session_ && dead_) {
            teardownSession(now, 2);
        }
        if (session_ && connected_ &&
            coap_session_get_state(session_) != COAP_SESSION_STATE_ESTABLISHED) {
            ESP_LOGW(TAG, "session state not ESTABLISHED -> reconnect");
            dead_ = true;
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
            if (coap_session_send_ping(session_) == COAP_INVALID_MID) {
                ++pingFailCount_;
                ESP_LOGW(TAG, "ping failed (%u/3)", static_cast<unsigned>(pingFailCount_));
                if (pingFailCount_ >= 3) {
                    ESP_LOGW(TAG, "ping failed x3 -> reconnect");
                    dead_ = true;
                }
            } else {
                pingFailCount_ = 0;
            }
            lastPingMs_ = now;
        }

        if (connected_) {
            progressObservations(now);
            retryFailedObservations(now);
            refreshRpcObserve(now);
        }
        // DTLS NSTART=1: hold uplink until r/cmd Observe is up + short quiet
        // window, else platform session loses RPC Observe under telemetry burst.
        if (connected_ && rpcObserveOk() && now >= uplinkHoldoffMs_) {
            drainQueue();
        }
        coap_io_process(ctx_, kTickMs);
    }

    if (session_) {
        teardownSession(nowMs(), 3);
    }
    flushQueue(queue_);
    flushQueue(urgentQueue_);
    coap_free_context(ctx_);
    ctx_ = nullptr;
    ESP_LOGD(TAG, "task stop");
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
    ESP_LOGD(TAG, "dtls %s:%u", host_.c_str(), static_cast<unsigned>(port_));
}

void Client::onEstablished(uint64_t now)
{
    connected_ = true;
    stateEmitted_ = false;
    pingFailCount_ = 0;
    backoffMs_ = reconnectMinMs_;
    lastPingMs_ = now;
    observeOk_.fill(false);
    observeRetryMs_ = 0;
    observesDeadlineMs_ = now + 20'000; // still require r/cmd (see maybeEmitConnected)
    uplinkHoldoffMs_ = now + 60'000;    // until settle moves this earlier
    nextRpcObserveRefreshMs_ = 0;
    ESP_LOGD(TAG, "session %s:%u", host_.c_str(), static_cast<unsigned>(port_));

    observeNext_ = 0;
    nextObserveMs_ = now;
    subscribeObservations();
    // Defer onState(connected) until Observe ACKs (or deadline) — see maybeEmitConnected.
}

void Client::teardownSession(uint64_t now, uint8_t reason)
{
    const bool wasConnected = stateEmitted_;
    connected_ = false;
    stateEmitted_ = false;
    observesDeadlineMs_ = 0;
    established_ = false;
    dead_ = false;

    // Best-effort Observe deregister (Observe=1) before release so the platform
    // drops observers immediately. Session object may still linger until idle
    // timeout — platform prefers CoAP for RPC while the ghost exists.
    if (session_ && wasConnected && observeCount_ > 0) {
        static const uint8_t kDereg[1] = {1};
        for (size_t i = 0; i < observeCount_; ++i) {
            coap_pdu_t* pdu = coap_new_pdu(COAP_MESSAGE_NON, COAP_REQUEST_CODE_GET, session_);
            if (!pdu) {
                break;
            }
            const uint8_t token = static_cast<uint8_t>(i);
            coap_add_token(pdu, 1, &token);
            addPath(pdu, observe_[i]);
            coap_add_option(pdu, COAP_OPTION_OBSERVE, 1, kDereg);
            (void)coap_send(session_, pdu);
        }
        coap_io_process(ctx_, 50);
    }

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

bool Client::allObservesOk() const
{
    if (observeCount_ == 0) {
        return true;
    }
    if (observeNext_ < observeCount_) {
        return false;
    }
    for (size_t i = 0; i < observeCount_; ++i) {
        if (!observeOk_[i]) {
            return false;
        }
    }
    return true;
}

bool Client::rpcObserveOk() const
{
    for (size_t i = 0; i < observeCount_; ++i) {
        if (observe_[i] == "v1/r/cmd") {
            return observeOk_[i];
        }
    }
    return observeCount_ == 0;
}

void Client::maybeEmitConnected(uint64_t now)
{
    if (stateEmitted_ || !connected_) {
        return;
    }
    // Never soft-fail without RPC Observe — platform queues 32 downlinks otherwise.
    if (!rpcObserveOk()) {
        return;
    }
    const bool ready = allObservesOk();
    const bool deadline = observesDeadlineMs_ != 0 && now >= observesDeadlineMs_;
    if (!ready && !deadline) {
        return;
    }
    if (!ready) {
        ESP_LOGW(TAG, "Observe settle timeout — connected with non-RPC gaps");
        for (size_t i = 0; i < observeCount_; ++i) {
            if (!observeOk_[i]) {
                ESP_LOGW(TAG, "  missing observe: %s", observe_[i].c_str());
            }
        }
    } else {
        ESP_LOGI(TAG, "up %s:%u obs=%u",
                 host_.c_str(), static_cast<unsigned>(port_),
                 static_cast<unsigned>(observeCount_));
    }
    stateEmitted_ = true;
    uplinkHoldoffMs_ = now + 300; // let backlog notifies ACK before uplink
    nextRpcObserveRefreshMs_ = now + 20'000;
    StateChanged st{};
    st.connected = true;
    onState.emit(st);
}

void Client::refreshRpcObserve(uint64_t now)
{
    if (!session_ || !stateEmitted_ || observeNext_ < observeCount_) {
        return;
    }
    if (nextRpcObserveRefreshMs_ != 0 && now < nextRpcObserveRefreshMs_) {
        return;
    }
    int idx = -1;
    for (size_t i = 0; i < observeCount_; ++i) {
        if (observe_[i] == "v1/r/cmd") {
            idx = static_cast<int>(i);
            break;
        }
    }
    if (idx < 0) {
        return;
    }
    static const uint8_t kEmpty[1] = {0};
    coap_pdu_t* pdu = coap_new_pdu(COAP_MESSAGE_CON, COAP_REQUEST_CODE_GET, session_);
    if (!pdu) {
        nextRpcObserveRefreshMs_ = now + 2000;
        return;
    }
    const uint8_t token = static_cast<uint8_t>(idx);
    coap_add_token(pdu, 1, &token);
    addPath(pdu, observe_[static_cast<size_t>(idx)]);
    coap_add_option(pdu, COAP_OPTION_OBSERVE, 0, kEmpty);
    if (coap_send(session_, pdu) == COAP_INVALID_MID) {
        ESP_LOGW(TAG, "r/cmd Observe refresh send failed");
        nextRpcObserveRefreshMs_ = now + 2000;
        return;
    }
    ESP_LOGD(TAG, "r/cmd Observe refresh");
    nextRpcObserveRefreshMs_ = now + 20'000;
}

void Client::progressObservations(uint64_t now)
{
    if (!session_ || observeNext_ >= observeCount_ || now < nextObserveMs_) {
        maybeEmitConnected(now);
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
    ESP_LOGD(TAG, "observe %u/%u %s", static_cast<unsigned>(i + 1),
             static_cast<unsigned>(observeCount_), observe_[i].c_str());
    ++observeNext_;
    nextObserveMs_ = now + 750; // space CON observes for DTLS NSTART
    maybeEmitConnected(now);
}

void Client::retryFailedObservations(uint64_t now)
{
    if (!session_ || observeNext_ < observeCount_) {
        return; // initial wave still in progress
    }
    maybeEmitConnected(now);
    if (allObservesOk()) {
        observeRetryMs_ = 0;
        return;
    }
    if (observeRetryMs_ != 0 && now < observeRetryMs_) {
        return;
    }
    static const uint8_t kEmpty[1] = {0};
    for (size_t i = 0; i < observeCount_; ++i) {
        if (observeOk_[i]) {
            continue;
        }
        coap_pdu_t* pdu = coap_new_pdu(COAP_MESSAGE_CON, COAP_REQUEST_CODE_GET, session_);
        if (!pdu) {
            break;
        }
        const uint8_t token = static_cast<uint8_t>(i);
        coap_add_token(pdu, 1, &token);
        addPath(pdu, observe_[i]);
        coap_add_option(pdu, COAP_OPTION_OBSERVE, 0, kEmpty);
        if (coap_send(session_, pdu) == COAP_INVALID_MID) {
            ESP_LOGW(TAG, "observe retry send failed (%s)", observe_[i].c_str());
            break;
        }
        ESP_LOGD(TAG, "observe retry %s", observe_[i].c_str());
        // One CON per pass — NSTART=1 on DTLS. Retry sooner than before.
        observeRetryMs_ = now + 1000;
        return;
    }
}

void Client::drainQueue()
{
    // DTLS NSTART=1: one CON per tick. Prefer urgent (RPC r/res) over telemetry.
    Outgoing* item = nullptr;
    if (urgentQueue_ && urgentQueue_.receive(&item, 0) == pdTRUE) {
        // ok
    } else if (queue_ && queue_.receive(&item, 0) == pdTRUE) {
        // ok
    } else {
        return;
    }
    if (connected_ && session_) {
        sendOutgoing(item);
    } else {
        embed::heap::destroy(item);
    }
}

void Client::sendOutgoing(Outgoing* item)
{
    struct OutgoingDeleter {
        void operator()(Outgoing* p) const { embed::heap::destroy(p); }
    };
    std::unique_ptr<Outgoing, OutgoingDeleter> owner(item);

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
    {
        const size_t slot = pendingNext_++ % kPendingUplink;
        pendingTok_[slot] = static_cast<uint16_t>(
            (static_cast<uint16_t>(token[0]) << 8) | token[1]);
        std::snprintf(pendingPath_[slot], sizeof(pendingPath_[slot]), "%s", item->path);
    }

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
            embed::heap::free(body);
            coap_delete_pdu(pdu);
            return;
        }
    }

    if (coap_send(session_, pdu) == COAP_INVALID_MID) {
        ESP_LOGW(TAG, "send failed (%s)", item->path);
    }
}

} // namespace embed::coap
