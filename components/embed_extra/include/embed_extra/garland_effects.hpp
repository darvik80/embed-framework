#pragma once

#include <cstdint>

namespace embed::garland {

struct Strip {
    int gpio = 0;
    int length = 0;
};

struct Cmd {
    int gpio = 0;
    int offset = 0;
    int length = 0;
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    bool on = true;
};

/// Fill `out` (cap commands). Returns number written.
int paintFrame(const Strip* strips,
               int stripCount,
               const char* effect,
               int frame,
               Cmd* out,
               int cap);

[[nodiscard]] const char* normalizeEffect(const char* s);
[[nodiscard]] bool effectNeedsTick(const char* effect);

} // namespace embed::garland
