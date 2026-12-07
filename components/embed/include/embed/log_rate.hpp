#pragma once

#include "esp_timer.h"

#include <cstdint>

namespace embed {

/// Simple time-based rate limit for hot-path logs (disconnect flaps, queue drops).
/// Returns true when a log line should be emitted; `suppressed` is how many
/// were skipped since the previous allow (reset to 0 after a successful allow).
inline bool logRateAllow(int64_t& lastUs, uint32_t& suppressed, int64_t periodUs = 5'000'000)
{
    const int64_t now = esp_timer_get_time();
    if (lastUs != 0 && (now - lastUs) < periodUs) {
        ++suppressed;
        return false;
    }
    lastUs = now;
    return true;
}

} // namespace embed
