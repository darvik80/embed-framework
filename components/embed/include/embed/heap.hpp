#pragma once

/// PSRAM-aware alloc + low-level FreeRTOS create helpers for ESP targets.
///
/// Prefer RAII types in `embed/rtos.hpp` (`embed::Queue`, `Task`, `EventGroup`,
/// `Timer`, `StreamBuffer`) — they own the caps/ext delete flag.
///
/// External RAM is used only when BOTH are true:
///   1) Kconfig CONFIG_EMBED_PREFER_PSRAM=y (explicit opt-in)
///   2) Runtime SPIRAM size > 0
/// Otherwise helpers use internal DRAM / normal task create.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <utility>

#if defined(ESP_PLATFORM) && __has_include("esp_heap_caps.h")
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "sdkconfig.h"
#define EMBED_HEAP_CAPS 1
#else
#include <cstdlib>
#define EMBED_HEAP_CAPS 0
#endif

namespace embed::heap {

[[nodiscard]] inline bool hasPsram()
{
#if EMBED_HEAP_CAPS
    return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
#else
    return false;
#endif
}

/// Opt-in (Kconfig) AND hardware present.
[[nodiscard]] inline bool preferPsram()
{
#if EMBED_HEAP_CAPS && defined(CONFIG_EMBED_PREFER_PSRAM) && CONFIG_EMBED_PREFER_PSRAM
    return hasPsram();
#else
    return false;
#endif
}

/// malloc: PSRAM first only when preferPsram(); else internal/default.
[[nodiscard]] inline void* mallocPreferPsram(size_t n)
{
    if (n == 0) {
        return nullptr;
    }
#if EMBED_HEAP_CAPS
    if (preferPsram()) {
        void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p) {
            return p;
        }
    }
    return heap_caps_malloc(n, MALLOC_CAP_8BIT);
#else
    return std::malloc(n);
#endif
}

[[nodiscard]] inline void* callocPreferPsram(size_t count, size_t size)
{
    if (count != 0 && size > SIZE_MAX / count) {
        return nullptr;
    }
    const size_t n = count * size;
    void* p = mallocPreferPsram(n);
    if (p) {
        std::memset(p, 0, n);
    }
    return p;
}

/// Owns one heap_caps allocation (any caps, including DMA internal RAM).
class CapsBuf {
public:
    CapsBuf() = default;
    ~CapsBuf() { reset(); }

    CapsBuf(const CapsBuf&) = delete;
    CapsBuf& operator=(const CapsBuf&) = delete;

    CapsBuf(CapsBuf&& other) noexcept : ptr_(other.ptr_), len_(other.len_)
    {
        other.ptr_ = nullptr;
        other.len_ = 0;
    }
    CapsBuf& operator=(CapsBuf&& other) noexcept
    {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            len_ = other.len_;
            other.ptr_ = nullptr;
            other.len_ = 0;
        }
        return *this;
    }

    [[nodiscard]] static CapsBuf alloc(size_t n, uint32_t caps)
    {
        CapsBuf out;
        if (n == 0) {
            return out;
        }
#if EMBED_HEAP_CAPS
        out.ptr_ = heap_caps_malloc(n, caps);
#else
        (void)caps;
        out.ptr_ = std::malloc(n);
#endif
        if (out.ptr_) {
            out.len_ = n;
        }
        return out;
    }

    void reset()
    {
        if (ptr_) {
#if EMBED_HEAP_CAPS
            heap_caps_free(ptr_);
#else
            std::free(ptr_);
#endif
            ptr_ = nullptr;
        }
        len_ = 0;
    }

    [[nodiscard]] void* get() const { return ptr_; }
    [[nodiscard]] size_t size() const { return len_; }
    explicit operator bool() const { return ptr_ != nullptr; }

private:
    void*  ptr_ = nullptr;
    size_t len_ = 0;
};

/// Placement-new on prefer-PSRAM memory. Null on OOM. No throwing `new`.
template <class T, class... Args>
[[nodiscard]] T* construct(Args&&... args)
{
    void* mem = mallocPreferPsram(sizeof(T));
    if (!mem) {
        return nullptr;
    }
    return new (mem) T(std::forward<Args>(args)...);
}

template <class T>
void destroy(T* p)
{
    if (!p) {
        return;
    }
    p->~T();
    free(p);
}

inline void free(void* p)
{
#if EMBED_HEAP_CAPS
    heap_caps_free(p);
#else
    std::free(p);
#endif
}

#if EMBED_HEAP_CAPS

/// Create task; stack in PSRAM only when preferPsram() + ALLOW_EXT_MEM.
/// @param outExtStack true if stack used caps alloc (delete via deleteTask/deleteSelf).
inline BaseType_t createPinnedPreferPsram(
    TaskFunction_t fn,
    const char* name,
    uint32_t stackBytes,
    void* arg,
    UBaseType_t prio,
    TaskHandle_t* out,
    BaseType_t core,
    bool* outExtStack)
{
    if (outExtStack) {
        *outExtStack = false;
    }
#if defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) && \
    CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
    if (preferPsram()) {
        const BaseType_t r = xTaskCreatePinnedToCoreWithCaps(
            fn, name, stackBytes, arg, prio, out, core,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (r == pdPASS) {
            if (outExtStack) {
                *outExtStack = true;
            }
            return r;
        }
    }
#endif
    return xTaskCreatePinnedToCore(fn, name, stackBytes, arg, prio, out, core);
}

inline BaseType_t createPreferPsram(
    TaskFunction_t fn,
    const char* name,
    uint32_t stackBytes,
    void* arg,
    UBaseType_t prio,
    TaskHandle_t* out,
    bool* outExtStack)
{
    return createPinnedPreferPsram(
        fn, name, stackBytes, arg, prio, out, tskNO_AFFINITY, outExtStack);
}

inline void deleteTask(TaskHandle_t h, bool extStack)
{
    if (!h) {
        return;
    }
    if (extStack) {
        vTaskDeleteWithCaps(h);
    } else {
        vTaskDelete(h);
    }
}

inline void deleteSelf(bool extStack)
{
    if (extStack) {
        vTaskDeleteWithCaps(nullptr);
    } else {
        vTaskDelete(nullptr);
    }
}

/// Queue storage in PSRAM only when preferPsram(); else internal.
inline QueueHandle_t createQueuePreferPsram(
    UBaseType_t len,
    UBaseType_t itemSize,
    bool* outExt)
{
    if (outExt) {
        *outExt = false;
    }
    if (preferPsram()) {
        QueueHandle_t q = xQueueCreateWithCaps(
            len, itemSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (q) {
            if (outExt) {
                *outExt = true;
            }
            return q;
        }
    }
    return xQueueCreate(len, itemSize);
}

inline void deleteQueue(QueueHandle_t q, bool ext)
{
    if (!q) {
        return;
    }
    if (ext) {
        vQueueDeleteWithCaps(q);
    } else {
        vQueueDelete(q);
    }
}

#endif // EMBED_HEAP_CAPS

} // namespace embed::heap
