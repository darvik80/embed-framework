#pragma once

#include "embed/bytes.hpp"

#include <cstdint>
#include <cstddef>
#include <span>

namespace embed::display {

/// Decode PNG to RGBA8888. Empty `out` on failure.
/// Returns 0 on success, non-zero error code on failure.
int png_decode_rgba(std::span<const uint8_t> png, embed::bytes& out,
                    uint32_t* w, uint32_t* h);

} // namespace embed::display
