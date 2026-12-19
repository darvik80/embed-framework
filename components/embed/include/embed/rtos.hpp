#pragma once

/// RAII FreeRTOS primitives with optional prefer-PSRAM storage.
///
/// Owns create/delete pairing (no manual `bool ext`). Use instead of raw
/// `xQueueCreate` + `vQueueDeleteWithCaps` mismatch.
///
/// Placement via `MemPlace` (default PreferPsram). Force DRAM with
/// `MemPlace::Internal` (DMA / ISR-friendly paths).

#include "embed/heap.hpp"

#if EMBED_HEAP_CAPS

#include "esp_event.h"
#include "esp_timer.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/timers.h"

#include <utility>

namespace embed {

/// Where object storage / task stack may live.
enum class MemPlace : uint8_t {
    PreferPsram, ///< CONFIG + SPIRAM present → try PSRAM, else internal
    Internal,    ///< force internal DRAM
    Psram,       ///< force SPIRAM; create fails if unavailable (no silent fallback)
};

namespace rtos_detail {

inline constexpr UBaseType_t kPsramCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
inline constexpr UBaseType_t kInternalCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

[[nodiscard]] inline bool wantPsram(MemPlace place) {
    switch (place) {
    case MemPlace::Internal:
        return false;
    case MemPlace::Psram:
        return heap::hasPsram();
    case MemPlace::PreferPsram:
    default:
        return heap::preferPsram();
    }
}

[[nodiscard]] inline bool allowInternalFallback(MemPlace place) {
    return place != MemPlace::Psram;
}

[[nodiscard]] inline void* mallocPlace(size_t n, MemPlace place) {
    if (n == 0) {
        return nullptr;
    }
    if (wantPsram(place)) {
        void* p = heap_caps_malloc(n, kPsramCaps);
        if (p || !allowInternalFallback(place)) {
            return p;
        }
    }
    return heap_caps_malloc(n, kInternalCaps);
}

} // namespace rtos_detail

// ── Queue ──────────────────────────────────────────────────────────────

class Queue {
public:
    Queue() = default;
    ~Queue() { reset(); }

    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;

    Queue(Queue&& o) noexcept : h_(o.h_), ext_(o.ext_) {
        o.h_ = nullptr;
        o.ext_ = false;
    }
    Queue& operator=(Queue&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = o.h_;
            ext_ = o.ext_;
            o.h_ = nullptr;
            o.ext_ = false;
        }
        return *this;
    }

    /// Create queue. Default PreferPsram; use Internal for forced DRAM.
    [[nodiscard]] static Queue create(
        UBaseType_t len,
        UBaseType_t itemSize,
        MemPlace place = MemPlace::PreferPsram)
    {
        Queue q;
        if (len == 0 || itemSize == 0) {
            return q;
        }
        if (rtos_detail::wantPsram(place)) {
            q.h_ = xQueueCreateWithCaps(len, itemSize, rtos_detail::kPsramCaps);
            if (q.h_) {
                q.ext_ = true;
                return q;
            }
            if (!rtos_detail::allowInternalFallback(place)) {
                return q;
            }
        }
        q.h_ = xQueueCreate(len, itemSize);
        q.ext_ = false;
        return q;
    }

    template <typename T>
    [[nodiscard]] static Queue create(
        UBaseType_t len,
        MemPlace place = MemPlace::PreferPsram)
    {
        return create(len, static_cast<UBaseType_t>(sizeof(T)), place);
    }

    [[nodiscard]] bool valid() const { return h_ != nullptr; }
    explicit operator bool() const { return valid(); }

    [[nodiscard]] QueueHandle_t get() const { return h_; }
    [[nodiscard]] QueueHandle_t handle() const { return h_; }

    /// Release ownership without delete (rare).
    QueueHandle_t release() {
        QueueHandle_t h = h_;
        h_ = nullptr;
        ext_ = false;
        return h;
    }

    void reset() {
        if (!h_) {
            return;
        }
        if (ext_) {
            vQueueDeleteWithCaps(h_);
        } else {
            vQueueDelete(h_);
        }
        h_ = nullptr;
        ext_ = false;
    }

    [[nodiscard]] bool usesPsram() const { return ext_; }

    BaseType_t send(const void* item, TickType_t wait = 0) {
        return h_ ? xQueueSend(h_, item, wait) : errQUEUE_FULL;
    }
    BaseType_t sendBack(const void* item, TickType_t wait = 0) {
        return h_ ? xQueueSendToBack(h_, item, wait) : errQUEUE_FULL;
    }
    BaseType_t sendFront(const void* item, TickType_t wait = 0) {
        return h_ ? xQueueSendToFront(h_, item, wait) : errQUEUE_FULL;
    }
    BaseType_t receive(void* item, TickType_t wait = portMAX_DELAY) {
        return h_ ? xQueueReceive(h_, item, wait) : pdFALSE;
    }
    [[nodiscard]] UBaseType_t waiting() const {
        return h_ ? uxQueueMessagesWaiting(h_) : 0;
    }
    void flush() {
        if (h_) {
            xQueueReset(h_);
        }
    }

private:
    QueueHandle_t h_ = nullptr;
    bool ext_ = false;
};

// ── Task ───────────────────────────────────────────────────────────────

class Task {
public:
    Task() = default;
    ~Task() { reset(); }

    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;

    Task(Task&& o) noexcept : h_(o.h_), ext_(o.ext_) {
        o.h_ = nullptr;
        o.ext_ = false;
    }
    Task& operator=(Task&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = o.h_;
            ext_ = o.ext_;
            o.h_ = nullptr;
            o.ext_ = false;
        }
        return *this;
    }

    [[nodiscard]] static Task createPinned(
        TaskFunction_t fn,
        const char* name,
        uint32_t stackBytes,
        void* arg,
        UBaseType_t prio,
        BaseType_t core = tskNO_AFFINITY,
        MemPlace place = MemPlace::PreferPsram)
    {
        Task t;
        TaskHandle_t h = nullptr;
        if (rtos_detail::wantPsram(place)) {
#if defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) && \
    CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
            const BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
                fn, name, stackBytes, arg, prio, &h, core, rtos_detail::kPsramCaps);
            if (ok == pdPASS && h) {
                t.h_ = h;
                t.ext_ = true;
                return t;
            }
#endif
            if (!rtos_detail::allowInternalFallback(place)) {
                return t;
            }
        }
        const BaseType_t ok =
            xTaskCreatePinnedToCore(fn, name, stackBytes, arg, prio, &h, core);
        if (ok == pdPASS && h) {
            t.h_ = h;
            t.ext_ = false;
        }
        return t;
    }

    [[nodiscard]] static Task create(
        TaskFunction_t fn,
        const char* name,
        uint32_t stackBytes,
        void* arg,
        UBaseType_t prio,
        MemPlace place = MemPlace::PreferPsram)
    {
        return createPinned(fn, name, stackBytes, arg, prio, tskNO_AFFINITY, place);
    }

    [[nodiscard]] bool valid() const { return h_ != nullptr; }
    explicit operator bool() const { return valid(); }

    [[nodiscard]] TaskHandle_t get() const { return h_; }
    [[nodiscard]] TaskHandle_t handle() const { return h_; }
    [[nodiscard]] bool usesPsramStack() const { return ext_; }

    TaskHandle_t release() {
        TaskHandle_t h = h_;
        h_ = nullptr;
        ext_ = false;
        return h;
    }

    /// Delete from another task (or after join). No-op if already cleared.
    void reset() {
        if (!h_) {
            return;
        }
        heap::deleteTask(h_, ext_);
        h_ = nullptr;
        ext_ = false;
    }

    /// Call from the running task body before exit (self-delete). Clears ownership.
    void suicide() {
        const bool ext = ext_;
        h_ = nullptr;
        ext_ = false;
        heap::deleteSelf(ext);
    }

private:
    TaskHandle_t h_ = nullptr;
    bool ext_ = false;
};

// ── EventGroup ─────────────────────────────────────────────────────────

class EventGroup {
public:
    EventGroup() = default;
    ~EventGroup() { reset(); }

    EventGroup(const EventGroup&) = delete;
    EventGroup& operator=(const EventGroup&) = delete;

    EventGroup(EventGroup&& o) noexcept : h_(o.h_), ext_(o.ext_) {
        o.h_ = nullptr;
        o.ext_ = false;
    }
    EventGroup& operator=(EventGroup&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = o.h_;
            ext_ = o.ext_;
            o.h_ = nullptr;
            o.ext_ = false;
        }
        return *this;
    }

    [[nodiscard]] static EventGroup create(MemPlace place = MemPlace::PreferPsram) {
        EventGroup g;
        if (rtos_detail::wantPsram(place)) {
            g.h_ = xEventGroupCreateWithCaps(rtos_detail::kPsramCaps);
            if (g.h_) {
                g.ext_ = true;
                return g;
            }
            if (!rtos_detail::allowInternalFallback(place)) {
                return g;
            }
        }
        g.h_ = xEventGroupCreate();
        g.ext_ = false;
        return g;
    }

    [[nodiscard]] bool valid() const { return h_ != nullptr; }
    explicit operator bool() const { return valid(); }

    [[nodiscard]] EventGroupHandle_t get() const { return h_; }
    [[nodiscard]] EventGroupHandle_t handle() const { return h_; }

    EventGroupHandle_t release() {
        EventGroupHandle_t h = h_;
        h_ = nullptr;
        ext_ = false;
        return h;
    }

    void reset() {
        if (!h_) {
            return;
        }
        if (ext_) {
            vEventGroupDeleteWithCaps(h_);
        } else {
            vEventGroupDelete(h_);
        }
        h_ = nullptr;
        ext_ = false;
    }

    [[nodiscard]] bool usesPsram() const { return ext_; }

    EventBits_t setBits(EventBits_t bits) {
        return h_ ? xEventGroupSetBits(h_, bits) : 0;
    }
    EventBits_t clearBits(EventBits_t bits) {
        return h_ ? xEventGroupClearBits(h_, bits) : 0;
    }
    [[nodiscard]] EventBits_t bits() const {
        return h_ ? xEventGroupGetBits(h_) : 0;
    }
    EventBits_t wait(
        EventBits_t bits,
        BaseType_t clearOnExit,
        BaseType_t waitAll,
        TickType_t waitTicks = portMAX_DELAY)
    {
        return h_ ? xEventGroupWaitBits(h_, bits, clearOnExit, waitAll, waitTicks) : 0;
    }

private:
    EventGroupHandle_t h_ = nullptr;
    bool ext_ = false;
};

// ── Timer (FreeRTOS software timer) ────────────────────────────────────

class Timer {
public:
    Timer() = default;
    ~Timer() { reset(); }

    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;

    Timer(Timer&& o) noexcept
        : h_(o.h_), storage_(o.storage_), ownStorage_(o.ownStorage_)
    {
        o.h_ = nullptr;
        o.storage_ = nullptr;
        o.ownStorage_ = false;
    }
    Timer& operator=(Timer&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = o.h_;
            storage_ = o.storage_;
            ownStorage_ = o.ownStorage_;
            o.h_ = nullptr;
            o.storage_ = nullptr;
            o.ownStorage_ = false;
        }
        return *this;
    }

    /// Create software timer. Static storage placement via `place`.
    [[nodiscard]] static Timer create(
        const char* name,
        TickType_t periodTicks,
        bool autoReload,
        void* timerId,
        TimerCallbackFunction_t callback,
        MemPlace place = MemPlace::PreferPsram)
    {
        Timer t;
        if (!callback || periodTicks == 0) {
            return t;
        }
        auto* st = static_cast<StaticTimer_t*>(
            rtos_detail::mallocPlace(sizeof(StaticTimer_t), place));
        if (st) {
            t.h_ = xTimerCreateStatic(
                name, periodTicks, autoReload ? pdTRUE : pdFALSE, timerId, callback, st);
            if (t.h_) {
                t.storage_ = st;
                t.ownStorage_ = true;
                return t;
            }
            heap::free(st);
            if (!rtos_detail::allowInternalFallback(place)) {
                return t;
            }
        } else if (!rtos_detail::allowInternalFallback(place)) {
            return t;
        }
        // Dynamic timer (FreeRTOS heap) — Internal / Prefer fallback.
        t.h_ = xTimerCreate(
            name, periodTicks, autoReload ? pdTRUE : pdFALSE, timerId, callback);
        t.storage_ = nullptr;
        t.ownStorage_ = false;
        return t;
    }

    [[nodiscard]] bool valid() const { return h_ != nullptr; }
    explicit operator bool() const { return valid(); }

    [[nodiscard]] TimerHandle_t get() const { return h_; }
    [[nodiscard]] TimerHandle_t handle() const { return h_; }

    void reset() {
        if (h_) {
            // Must not be active; stop then delete.
            (void)xTimerStop(h_, portMAX_DELAY);
            (void)xTimerDelete(h_, portMAX_DELAY);
            h_ = nullptr;
        }
        if (ownStorage_ && storage_) {
            heap::free(storage_);
        }
        storage_ = nullptr;
        ownStorage_ = false;
    }

    [[nodiscard]] bool usesPsramStorage() const { return ownStorage_; }

    BaseType_t start(TickType_t wait = 0) {
        return h_ ? xTimerStart(h_, wait) : pdFAIL;
    }
    BaseType_t stop(TickType_t wait = 0) {
        return h_ ? xTimerStop(h_, wait) : pdFAIL;
    }
    BaseType_t changePeriod(TickType_t period, TickType_t wait = 0) {
        return h_ ? xTimerChangePeriod(h_, period, wait) : pdFAIL;
    }
    BaseType_t resetTimer(TickType_t wait = 0) {
        return h_ ? xTimerReset(h_, wait) : pdFAIL;
    }

private:
    TimerHandle_t h_ = nullptr;
    StaticTimer_t* storage_ = nullptr;
    bool ownStorage_ = false;
};

// ── StreamBuffer ───────────────────────────────────────────────────────

class StreamBuffer {
public:
    StreamBuffer() = default;
    ~StreamBuffer() { reset(); }

    StreamBuffer(const StreamBuffer&) = delete;
    StreamBuffer& operator=(const StreamBuffer&) = delete;

    StreamBuffer(StreamBuffer&& o) noexcept : h_(o.h_), ext_(o.ext_) {
        o.h_ = nullptr;
        o.ext_ = false;
    }
    StreamBuffer& operator=(StreamBuffer&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = o.h_;
            ext_ = o.ext_;
            o.h_ = nullptr;
            o.ext_ = false;
        }
        return *this;
    }

    [[nodiscard]] static StreamBuffer create(
        size_t sizeBytes,
        size_t triggerLevelBytes,
        MemPlace place = MemPlace::PreferPsram)
    {
        StreamBuffer b;
        if (sizeBytes == 0) {
            return b;
        }
        if (rtos_detail::wantPsram(place)) {
            b.h_ = xStreamBufferCreateWithCaps(
                sizeBytes, triggerLevelBytes, rtos_detail::kPsramCaps);
            if (b.h_) {
                b.ext_ = true;
                return b;
            }
            if (!rtos_detail::allowInternalFallback(place)) {
                return b;
            }
        }
        b.h_ = xStreamBufferCreate(sizeBytes, triggerLevelBytes);
        b.ext_ = false;
        return b;
    }

    [[nodiscard]] bool valid() const { return h_ != nullptr; }
    explicit operator bool() const { return valid(); }

    [[nodiscard]] StreamBufferHandle_t get() const { return h_; }
    [[nodiscard]] StreamBufferHandle_t handle() const { return h_; }

    StreamBufferHandle_t release() {
        StreamBufferHandle_t h = h_;
        h_ = nullptr;
        ext_ = false;
        return h;
    }

    void reset() {
        if (!h_) {
            return;
        }
        if (ext_) {
            vStreamBufferDeleteWithCaps(h_);
        } else {
            vStreamBufferDelete(h_);
        }
        h_ = nullptr;
        ext_ = false;
    }

    [[nodiscard]] bool usesPsram() const { return ext_; }

    size_t send(const void* data, size_t len, TickType_t wait = 0) {
        return h_ ? xStreamBufferSend(h_, data, len, wait) : 0;
    }
    size_t receive(void* data, size_t len, TickType_t wait = portMAX_DELAY) {
        return h_ ? xStreamBufferReceive(h_, data, len, wait) : 0;
    }
    [[nodiscard]] size_t bytesAvailable() const {
        return h_ ? xStreamBufferBytesAvailable(h_) : 0;
    }
    [[nodiscard]] size_t spacesAvailable() const {
        return h_ ? xStreamBufferSpacesAvailable(h_) : 0;
    }
    BaseType_t resetBuffer() {
        return h_ ? xStreamBufferReset(h_) : pdFAIL;
    }

private:
    StreamBufferHandle_t h_ = nullptr;
    bool ext_ = false;
};

// ── Mutex ──────────────────────────────────────────────────────────────

class Mutex {
public:
    Mutex() = default;
    ~Mutex() { reset(); }

    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;

    [[nodiscard]] bool create()
    {
        if (!handle_) {
            handle_ = xSemaphoreCreateMutex();
        }
        return handle_ != nullptr;
    }

    void reset()
    {
        if (handle_) {
            vSemaphoreDelete(handle_);
            handle_ = nullptr;
        }
    }

    void lock()
    {
        if (handle_) {
            xSemaphoreTake(handle_, portMAX_DELAY);
        }
    }

    void unlock()
    {
        if (handle_) {
            xSemaphoreGive(handle_);
        }
    }

    [[nodiscard]] SemaphoreHandle_t get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

private:
    SemaphoreHandle_t handle_ = nullptr;
};

class RecursiveMutex {
public:
    RecursiveMutex() = default;
    ~RecursiveMutex() { reset(); }

    RecursiveMutex(const RecursiveMutex&) = delete;
    RecursiveMutex& operator=(const RecursiveMutex&) = delete;

    [[nodiscard]] bool create()
    {
        if (!handle_) {
            handle_ = xSemaphoreCreateRecursiveMutex();
        }
        return handle_ != nullptr;
    }

    void reset()
    {
        if (handle_) {
            vSemaphoreDelete(handle_);
            handle_ = nullptr;
        }
    }

    void lock()
    {
        if (handle_) {
            xSemaphoreTakeRecursive(handle_, portMAX_DELAY);
        }
    }

    void unlock()
    {
        if (handle_) {
            xSemaphoreGiveRecursive(handle_);
        }
    }

    explicit operator bool() const { return handle_ != nullptr; }

private:
    SemaphoreHandle_t handle_ = nullptr;
};

/// Takes `mutex` for the lifetime of the guard.
class LockGuard {
public:
    explicit LockGuard(Mutex& mutex) : mutex_(&mutex) { mutex_->lock(); }
    ~LockGuard() { mutex_->unlock(); }

    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;

private:
    Mutex* mutex_ = nullptr;
};

class RecursiveLockGuard {
public:
    explicit RecursiveLockGuard(RecursiveMutex& mutex) : mutex_(&mutex) { mutex_->lock(); }
    ~RecursiveLockGuard() { mutex_->unlock(); }

    RecursiveLockGuard(const RecursiveLockGuard&) = delete;
    RecursiveLockGuard& operator=(const RecursiveLockGuard&) = delete;

private:
    RecursiveMutex* mutex_ = nullptr;
};

// ── Binary semaphore ───────────────────────────────────────────────────

class BinarySemaphore {
public:
    BinarySemaphore() = default;
    ~BinarySemaphore() { reset(); }

    BinarySemaphore(const BinarySemaphore&) = delete;
    BinarySemaphore& operator=(const BinarySemaphore&) = delete;

    [[nodiscard]] bool create()
    {
        if (!handle_) {
            handle_ = xSemaphoreCreateBinary();
        }
        return handle_ != nullptr;
    }

    void reset()
    {
        if (handle_) {
            vSemaphoreDelete(handle_);
            handle_ = nullptr;
        }
    }

    [[nodiscard]] bool take(TickType_t wait = portMAX_DELAY)
    {
        return handle_ && xSemaphoreTake(handle_, wait) == pdTRUE;
    }

    void give()
    {
        if (handle_) {
            xSemaphoreGive(handle_);
        }
    }

    /// Returns true when a higher-priority task was woken.
    bool giveFromIsr()
    {
        if (!handle_) {
            return false;
        }
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(handle_, &woken);
        return woken == pdTRUE;
    }

    explicit operator bool() const { return handle_ != nullptr; }

private:
    SemaphoreHandle_t handle_ = nullptr;
};

// ── esp_timer ──────────────────────────────────────────────────────────

/// Owns an esp_timer. `reset()` stops and deletes it.
class EspTimer {
public:
    EspTimer() = default;
    ~EspTimer() { reset(); }

    EspTimer(const EspTimer&) = delete;
    EspTimer& operator=(const EspTimer&) = delete;

    EspTimer(EspTimer&& other) noexcept : handle_(other.handle_)
    {
        other.handle_ = nullptr;
    }
    EspTimer& operator=(EspTimer&& other) noexcept
    {
        if (this != &other) {
            reset();
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    [[nodiscard]] bool create(const esp_timer_create_args_t& args)
    {
        reset();
        return esp_timer_create(&args, &handle_) == ESP_OK;
    }

    [[nodiscard]] bool startPeriodic(uint64_t periodUs)
    {
        return handle_ && esp_timer_start_periodic(handle_, periodUs) == ESP_OK;
    }

    [[nodiscard]] bool startOnce(uint64_t timeoutUs)
    {
        return handle_ && esp_timer_start_once(handle_, timeoutUs) == ESP_OK;
    }

    void stop()
    {
        if (handle_) {
            esp_timer_stop(handle_);
        }
    }

    void reset()
    {
        if (!handle_) {
            return;
        }
        esp_timer_stop(handle_);
        esp_timer_delete(handle_);
        handle_ = nullptr;
    }

    [[nodiscard]] esp_timer_handle_t get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

private:
    esp_timer_handle_t handle_ = nullptr;
};

// ── esp_event handler instance ─────────────────────────────────────────

/// Owns one `esp_event_handler_instance_t` registration.
class EventSubscription {
public:
    EventSubscription() = default;
    ~EventSubscription() { reset(); }

    EventSubscription(const EventSubscription&) = delete;
    EventSubscription& operator=(const EventSubscription&) = delete;

    [[nodiscard]] esp_err_t subscribe(
        esp_event_base_t base,
        int32_t id,
        esp_event_handler_t handler,
        void* arg)
    {
        reset();
        base_ = base;
        id_ = id;
        const esp_err_t err =
            esp_event_handler_instance_register(base, id, handler, arg, &instance_);
        if (err != ESP_OK) {
            instance_ = nullptr;
        }
        return err;
    }

    void reset()
    {
        if (!instance_) {
            return;
        }
        esp_event_handler_instance_unregister(base_, id_, instance_);
        instance_ = nullptr;
    }

    explicit operator bool() const { return instance_ != nullptr; }

private:
    esp_event_base_t base_ = nullptr;
    int32_t id_ = 0;
    esp_event_handler_instance_t instance_ = nullptr;
};

} // namespace embed

#endif // EMBED_HEAP_CAPS
