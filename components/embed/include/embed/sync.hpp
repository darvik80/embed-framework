#pragma once

/// RAII lock and esp_timer helpers. No heap beyond the RTOS objects themselves.

#include <cstdint>

#if defined(ESP_PLATFORM)
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#define EMBED_SYNC_IDF 1
#else
#define EMBED_SYNC_IDF 0
#endif

namespace embed {

#if EMBED_SYNC_IDF

/// Takes `mutex` for the lifetime of the guard. Null mutex is a no-op.
class LockGuard {
public:
    explicit LockGuard(SemaphoreHandle_t mutex) : mutex_(mutex)
    {
        if (mutex_) {
            xSemaphoreTake(mutex_, portMAX_DELAY);
        }
    }

    ~LockGuard()
    {
        if (mutex_) {
            xSemaphoreGive(mutex_);
        }
    }

    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;

private:
    SemaphoreHandle_t mutex_ = nullptr;
};

/// Owns a FreeRTOS mutex.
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

    [[nodiscard]] SemaphoreHandle_t get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

private:
    SemaphoreHandle_t handle_ = nullptr;
};

/// Owns an esp_timer. `reset()` stops and deletes it.
class EspTimer {
public:
    EspTimer() = default;
    ~EspTimer() { reset(); }

    EspTimer(const EspTimer&) = delete;
    EspTimer& operator=(const EspTimer&) = delete;

    [[nodiscard]] bool create(const esp_timer_create_args_t& args)
    {
        reset();
        return esp_timer_create(&args, &handle_) == ESP_OK;
    }

    [[nodiscard]] bool startPeriodic(uint64_t periodUs)
    {
        return handle_ && esp_timer_start_periodic(handle_, periodUs) == ESP_OK;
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

#endif // EMBED_SYNC_IDF

} // namespace embed
