#pragma once

#include "embed/message.hpp"
#include "embed/heap.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#if defined(ESP_PLATFORM) && __has_include("esp_heap_caps.h")
#include "esp_heap_caps.h"
#include "sdkconfig.h"
#define EMBED_BYTES_HEAP_CAPS 1
#else
#include <cstdlib>
#define EMBED_BYTES_HEAP_CAPS 0
#endif

namespace embed {

/// Effective max downlink blob (bytes). PSRAM boards use Kconfig full value;
/// DRAM-only boards clamp so one RPC cannot exhaust internal heap.
[[nodiscard]] inline size_t payloadMaxBytes()
{
#if EMBED_BYTES_HEAP_CAPS
#ifdef CONFIG_EMBED_PAYLOAD_MAX
    const size_t configured = static_cast<size_t>(CONFIG_EMBED_PAYLOAD_MAX);
#else
    const size_t configured = 4096;
#endif
#ifdef CONFIG_EMBED_PAYLOAD_MAX_NO_PSRAM
    const size_t noPsramCap = static_cast<size_t>(CONFIG_EMBED_PAYLOAD_MAX_NO_PSRAM);
#else
    const size_t noPsramCap = 1536;
#endif
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
        return configured < noPsramCap ? configured : noPsramCap;
    }
    return configured;
#else
    return 4096;
#endif
}

struct payload_ref;

/// Owning heap buffer (PSRAM-first on device, else internal / malloc). Not a Message.
struct bytes {
    uint8_t* data = nullptr;
    size_t   len  = 0;

    bytes() = default;
    bytes(const bytes&) = delete;
    bytes& operator=(const bytes&) = delete;

    bytes(bytes&& other) noexcept : data(other.data), len(other.len)
    {
        other.data = nullptr;
        other.len = 0;
    }

    bytes& operator=(bytes&& other) noexcept
    {
        if (this != &other) {
            free();
            data = other.data;
            len = other.len;
            other.data = nullptr;
            other.len = 0;
        }
        return *this;
    }

    ~bytes() { free(); }

    [[nodiscard]] static bytes alloc(size_t n)
    {
        bytes out;
        if (n == 0) {
            return out;
        }
        void* p = embed::heap::mallocPreferPsram(n);
        if (!p) {
            return out;
        }
        out.data = static_cast<uint8_t*>(p);
        out.len = n;
        return out;
    }

    /// Zeroed allocation. Empty on OOM.
    [[nodiscard]] static bytes calloc(size_t n)
    {
        bytes out = alloc(n);
        if (out.data) {
            std::memset(out.data, 0, n);
        }
        return out;
    }

    [[nodiscard]] std::span<uint8_t> span() noexcept
    {
        return data ? std::span<uint8_t>{data, len} : std::span<uint8_t>{};
    }

    [[nodiscard]] std::span<const uint8_t> span() const noexcept
    {
        return data ? std::span<const uint8_t>{data, len} : std::span<const uint8_t>{};
    }

    /// Copy `n` bytes from `src`. Empty on OOM / oversize.
    [[nodiscard]] static bytes copyOf(const void* src, size_t n)
    {
        if (!src || n == 0 || n > payloadMaxBytes()) {
            return {};
        }
        bytes out = alloc(n);
        if (out.data) {
            std::memcpy(out.data, src, n);
        }
        return out;
    }

    void free()
    {
        if (data) {
#if EMBED_BYTES_HEAP_CAPS
            heap_caps_free(data);
#else
            std::free(data);
#endif
            data = nullptr;
        }
        len = 0;
    }

    [[nodiscard]] explicit operator bool() const { return data != nullptr; }

    [[nodiscard]] payload_ref release();
};

/// Trivially-copyable payload handoff for Signal/Slot.
/// Single owner: producer frees on emit fail; exactly one consumer must free.
struct payload_ref {
    uint8_t* data = nullptr;
    uint16_t len  = 0;

    [[nodiscard]] bool empty() const { return data == nullptr || len == 0; }

    [[nodiscard]] std::string_view view() const
    {
        if (!data || len == 0) {
            return {};
        }
        return {reinterpret_cast<const char*>(data), static_cast<size_t>(len)};
    }

    void free()
    {
        if (data) {
#if EMBED_BYTES_HEAP_CAPS
            heap_caps_free(data);
#else
            std::free(data);
#endif
            data = nullptr;
        }
        len = 0;
    }
};
static_assert(Message<payload_ref>);

inline payload_ref bytes::release()
{
    payload_ref ref{};
    if (!data || len == 0 || len > 0xffffu) {
        free();
        return ref;
    }
    ref.data = data;
    ref.len = static_cast<uint16_t>(len);
    data = nullptr;
    len = 0;
    return ref;
}

[[nodiscard]] inline bytes adopt(payload_ref& ref)
{
    bytes out;
    out.data = ref.data;
    out.len = ref.len;
    ref.data = nullptr;
    ref.len = 0;
    return out;
}

} // namespace embed
