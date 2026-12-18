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
