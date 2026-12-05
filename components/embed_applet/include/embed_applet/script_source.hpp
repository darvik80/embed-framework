#pragma once

#include "embed_applet/runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace embed::script {

/// Max decoded bytes per source-get / source-chunk (fits MQTT ~1400 params/payload).
inline constexpr size_t kSourceChunkBytes = 384;

/// Download script bytes (chunked). `offset`/`max` optional (default 0 / kSourceChunkBytes).
applet::OpResult sourceGet(std::string_view name, size_t offset, size_t maxBytes);

/// Start inline upload of edited script (device must be stopped / missing).
applet::OpResult sourceBegin(std::string_view name, std::string_view lang, size_t size,
                             std::string_view sha256Hex);

/// Append base64 chunk at absolute `offset`.
applet::OpResult sourceChunk(std::string_view name, size_t offset, std::string_view dataB64);

/// Verify sha256, publish files, adopt applet. Optional manifest JSON text.
applet::OpResult sourceCommit(std::string_view name, std::string_view manifestJson);

applet::OpResult sourceAbort(std::string_view name);

} // namespace embed::script
