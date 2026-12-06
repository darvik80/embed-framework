#pragma once

#include "esp_err.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace embed::lua {

inline constexpr char kScriptPath[] = "/storage/apps/lua/main.lua";
inline constexpr size_t kScriptMaxBytes = 16384;
inline constexpr size_t kSourceGetMaxBytes = 12288;
inline constexpr size_t kChunkMax = 192;

/// Fixed-path script transfer (CRC-32 IEEE, hex).
esp_err_t sourceBegin(size_t size, uint32_t crc32Expected);
esp_err_t sourceChunk(uint32_t seq, uint32_t chunkCrc, const uint8_t* data, size_t len);
esp_err_t sourceEnd();
esp_err_t sourceAbort();

/// Read script into out (null-terminated if capacity allows). sizeOut/crcOut optional.
esp_err_t sourceGet(char* out, size_t cap, size_t* sizeOut, uint32_t* crcOut);

bool sourceTransferActive();

} // namespace embed::lua

namespace cogitor::iot {
class IotService;
class RpcParams;
}

namespace embed::lua {

/// Handles applet `source-*` actions. Returns true if consumed.
bool handleSourceRpc(cogitor::iot::IotService& iot,
                     std::string_view requestId,
                     const cogitor::iot::RpcParams& params);

} // namespace embed::lua
