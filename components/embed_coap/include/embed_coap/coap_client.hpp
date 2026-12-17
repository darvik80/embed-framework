#pragma once

#include "embed/embed.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

// Forward declarations of libcoap opaque types (defined in coap3/*.h).
struct coap_context_t;
struct coap_session_t;

namespace embed::coap {

/// CoAP request method (RFC 7252). Values match COAP_REQUEST_CODE_*.
enum class Method : uint8_t { Get = 1, Post = 2, Put = 3 };

/// Connection parameters. The client copies everything it needs.
struct ClientConfig {
    std::string_view host;          ///< IPv4 literal or DNS name
    uint16_t port = 5684;           ///< DTLS port
    std::string_view pskIdentity;   ///< e.g. "{product}.{device}"
    std::array<uint8_t, 32> psk{};  ///< 32-byte pre-shared key
    uint32_t pingIntervalMs = 45'000;
    uint32_t handshakeTimeoutMs = 30'000;
    uint32_t reconnectMinMs = 2'000;
    uint32_t reconnectMaxMs = 60'000;
};

/// Emitted on every session transition. `connected` is true once DTLS is up
/// and observe registrations have been sent.
struct StateChanged {
    bool connected = false;
    uint8_t reason = 0;
};
static_assert(embed::Message<StateChanged>);

/// Notification for an observed resource (RFC 7641). `path` has no leading '/'.
/// `payload` is a heap blob — single Slot must free or transfer.
struct Notification {
    embed::string<64> path;
    uint8_t code = 0;               ///< CoAP code: class << 5 | detail
    embed::payload_ref payload;
};
static_assert(embed::Message<Notification>);

/// CoAP-over-DTLS-PSK client on a single FreeRTOS task.
///
/// Thread model: all libcoap calls happen on the client task. Other tasks only
/// call request() (queued, copied) and observe()/start() before start().
/// Signals are emitted through the embed event loop, so slots run on the
/// event loop task.
///
/// Lifecycle: the task connects (with exponential backoff), sends one
/// Observe GET per registered path on every established session, pings every
/// `pingIntervalMs`, and reconnects after any failure.
class Client {
public:
    static constexpr size_t kMaxObserve = 8;

    explicit Client(const ClientConfig& config);
    ~Client();

    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    /// Register a resource to observe, e.g. "v1/a/res". Call before start().
    bool observe(std::string_view path);

    /// Spawn the client task. Idempotent.
    bool start();

    /// Ask the task to close the session and exit. Returns immediately.
    void stop();

    [[nodiscard]] bool isConnected() const { return connected_; }

    /// Queue a CON request (copies `body`). Returns false when not connected,
    /// the queue is full, or the path is too long. `contentFormat` 0 = none.
    /// `urgent` uses a priority queue (RPC responses) drained before telemetry.
    bool request(Method method, std::string_view path, std::string_view body,
                 uint16_t contentFormat = 0, bool urgent = false);

    [[nodiscard]] size_t outboundQueued() const;

    embed::Signal<StateChanged> onState;
    embed::Signal<Notification> onNotification;

private:
    struct Outgoing;

    std::string host_;
    uint16_t port_;
    std::string identity_;
    std::array<uint8_t, 32> psk_;
    uint32_t pingIntervalMs_;
    uint32_t handshakeTimeoutMs_;
    uint32_t reconnectMinMs_;
    uint32_t reconnectMaxMs_;

    static constexpr size_t kPathMax = 48;

    std::array<std::string, kMaxObserve> observe_{};
    std::array<bool, kMaxObserve> observeOk_{}; ///< true after 2.xx Observe ACK
    size_t observeCount_ = 0;
    size_t observeNext_ = 0;              ///< staggered Observe registration index
    uint64_t nextObserveMs_ = 0;
    uint64_t observeRetryMs_ = 0;         ///< next retry for missing Observe ACKs

    QueueHandle_t queue_ = nullptr;       ///< telemetry / heartbeat / attrs
    QueueHandle_t urgentQueue_ = nullptr; ///< RPC responses (drained first)
    TaskHandle_t task_ = nullptr;
    bool taskExtStack_ = false;
    volatile bool stop_ = false;
    volatile bool running_ = false;       ///< true while the client task is alive
    volatile bool connected_ = false;
    bool stateEmitted_ = false;           ///< onState(connected) after Observe settle
    uint64_t observesDeadlineMs_ = 0;     ///< fail-open if Observe ACKs stall
    uint64_t uplinkHoldoffMs_ = 0;        ///< quiet window after Observe settle
    uint64_t nextRpcObserveRefreshMs_ = 0;
    uint8_t pingFailCount_ = 0;           ///< reconnect only after consecutive ping fails

    // Owned by the client task only.
    coap_context_t* ctx_ = nullptr;
    coap_session_t* session_ = nullptr;
    volatile bool established_ = false;   ///< DTLS up, waiting for the task to finish setup
    volatile bool dead_ = false;          ///< session failed/closed, teardown pending
    uint64_t connectStartMs_ = 0;
    uint64_t lastPingMs_ = 0;
    uint64_t nextConnectMs_ = 0;
    uint32_t backoffMs_ = 0;
    uint16_t uplinkToken_ = 0;
    /// Map 2-byte uplink tokens → request path (libcoap `sent` may be null).
    static constexpr size_t kPendingUplink = 16;
    std::array<char[kPathMax], kPendingUplink> pendingPath_{};
    std::array<uint16_t, kPendingUplink> pendingTok_{};
    size_t pendingNext_ = 0;

    static void taskEntry(void* arg);
    void run();

    void beginConnect(uint64_t now);
    void onEstablished(uint64_t now);
    void teardownSession(uint64_t now, uint8_t reason);
    void scheduleRetry(uint64_t now);
    void subscribeObservations();
    void progressObservations(uint64_t now);
    void retryFailedObservations(uint64_t now);
    [[nodiscard]] bool allObservesOk() const;
    [[nodiscard]] bool rpcObserveOk() const;
    void maybeEmitConnected(uint64_t now);
    void refreshRpcObserve(uint64_t now);
    void drainQueue();
    void sendOutgoing(Outgoing* item);
    void flushQueue(QueueHandle_t q);

    friend struct CoapCallbacks;   ///< libcoap C callbacks, defined in coap_client.cpp
};

} // namespace embed::coap
