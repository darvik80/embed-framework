#include "embed_lua/lua_source.hpp"

#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/rpc_params.hpp"
#include "embed_applet/console_service.hpp"
#include "embed_applet/runtime.hpp"
#include "embed/heap.hpp"
#include "embed/registry.hpp"

#include "cJSON.h"

#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>

namespace embed::lua {
namespace {

bool rpcConsoleRunning()
{
    auto* console = embed::ServiceRegistry::instance()
                        .getService<embed::applet::ConsoleService>();
    return console && console->rpcEnabled();
}

int b64Val(char c) noexcept
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return 26 + (c - 'a');
    }
    if (c >= '0' && c <= '9') {
        return 52 + (c - '0');
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

int b64Decode(const char* src, uint8_t* dst, size_t cap) noexcept
{
    const size_t len = std::strlen(src);
    if (len == 0 || (len % 4u) != 0) {
        return -1;
    }
    size_t out = 0;
    for (size_t i = 0; i < len; i += 4u) {
        const int a = b64Val(src[i]);
        const int b = b64Val(src[i + 1]);
        const bool padC = (src[i + 2] == '=');
        const bool padD = (src[i + 3] == '=');
        const int c = padC ? 0 : b64Val(src[i + 2]);
        const int d = padD ? 0 : b64Val(src[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) {
            return -1;
        }
        if (padC && !padD) {
            return -1;
        }
        if ((padC || padD) && i + 4u != len) {
            return -1;
        }
        const uint32_t triple = (static_cast<uint32_t>(a) << 18) | (static_cast<uint32_t>(b) << 12) |
                                (static_cast<uint32_t>(c) << 6) | static_cast<uint32_t>(d);
        if (out >= cap) {
            return -1;
        }
        dst[out++] = static_cast<uint8_t>((triple >> 16) & 0xFFu);
        if (!padC) {
            if (out >= cap) {
                return -1;
            }
            dst[out++] = static_cast<uint8_t>((triple >> 8) & 0xFFu);
        }
        if (!padD) {
            if (out >= cap) {
                return -1;
            }
            dst[out++] = static_cast<uint8_t>(triple & 0xFFu);
        }
    }
    return static_cast<int>(out);
}

uint32_t parseHexU32(const std::string& s)
{
    size_t i = 0;
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        i = 2;
    }
    uint32_t v = 0;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v |= static_cast<uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v |= static_cast<uint32_t>(c - 'A' + 10);
        }
    }
    return v;
}

bool parseCrc32Field(const cogitor::iot::RpcParams& p, uint32_t& out)
{
    const std::string s = p.getString("crc32", "");
    if (!s.empty()) {
        out = parseHexU32(s);
        return true;
    }
    int64_t n = 0;
    if (p.get("crc32", n)) {
        out = static_cast<uint32_t>(n);
        return true;
    }
    out = 0;
    return false;
}

void softRestartLuaIfRunning()
{
    auto& rt = embed::applet::Runtime::instance();
    if (!rt.isRunning("lua")) {
        return;
    }
    (void)rt.stop("lua");
    (void)rt.start("lua");
}

} // namespace

bool handleSourceRpc(cogitor::iot::IotService& iot,
                     std::string_view requestId,
                     const cogitor::iot::RpcParams& p)
{
    const std::string action = p.getString("action", "");
    if (action != "source-begin" && action != "source-chunk" && action != "source-end" &&
        action != "source-abort" && action != "source-get") {
        return false;
    }

    const std::string name = p.getString("name", "lua");
    if (name != "lua" && !name.empty()) {
        iot.respondRpc(requestId, 400, "source only for lua", {});
        return true;
    }

    if (!rpcConsoleRunning()) {
        iot.respondRpc(requestId, 503, "rpc applet is not running", {});
        return true;
    }

    auto& rt = embed::applet::Runtime::instance();
    if (!rt.find("lua")) {
        iot.respondRpc(requestId, 404, "not installed", {});
        return true;
    }

    if (action == "source-get") {
        char* buf = static_cast<char*>(
            embed::heap::mallocPreferPsram(kSourceGetMaxBytes + 1));
        if (!buf) {
            iot.respondRpc(requestId, 500, "oom", {});
            return true;
        }
        size_t sz = 0;
        uint32_t crc = 0;
        const esp_err_t err = sourceGet(buf, kSourceGetMaxBytes + 1, &sz, &crc);
        if (err == ESP_ERR_INVALID_SIZE) {
            embed::heap::free(buf);
            iot.respondRpc(requestId, 413, "too large", {});
            return true;
        }
        if (err != ESP_OK) {
            embed::heap::free(buf);
            iot.respondRpc(requestId, 500, "read failed", {});
            return true;
        }
        cJSON* data = cJSON_CreateObject();
        cJSON_AddStringToObject(data, "text", buf);
        cJSON_AddNumberToObject(data, "size", static_cast<double>(sz));
        char hex[16];
        std::snprintf(hex, sizeof(hex), "%08lx", static_cast<unsigned long>(crc));
        cJSON_AddStringToObject(data, "crc32", hex);
        char* printed = cJSON_PrintUnformatted(data);
        cJSON_Delete(data);
        embed::heap::free(buf);
        iot.respondRpc(requestId, 0, "ok", printed ? printed : "{}");
        free(printed);
        return true;
    }

    if (action == "source-begin") {
        const int size = p.getInt("size", 0);
        uint32_t crc = 0;
        if (!parseCrc32Field(p, crc)) {
            iot.respondRpc(requestId, 400, "bad crc32", {});
            return true;
        }
        const esp_err_t err = sourceBegin(static_cast<size_t>(size), crc);
        if (err == ESP_ERR_INVALID_SIZE) {
            iot.respondRpc(requestId, 400, "bad size", {});
            return true;
        }
        if (err != ESP_OK) {
            iot.respondRpc(requestId, 500, "begin failed", {});
            return true;
        }
        iot.respondRpc(requestId, 0, "ok", {});
        return true;
    }

    if (action == "source-chunk") {
        const int seq = p.getInt("seq", -1);
        uint32_t chunkCrc = 0;
        if (!parseCrc32Field(p, chunkCrc)) {
            iot.respondRpc(requestId, 400, "bad crc32", {});
            return true;
        }
        const std::string b64 = p.getString("data", "");
        uint8_t raw[kChunkMax];
        const int n = b64Decode(b64.c_str(), raw, sizeof(raw));
        if (n < 0) {
            iot.respondRpc(requestId, 400, "bad base64", {});
            return true;
        }
        const esp_err_t err =
            sourceChunk(static_cast<uint32_t>(seq), chunkCrc, raw, static_cast<size_t>(n));
        if (err == ESP_ERR_INVALID_CRC) {
            iot.respondRpc(requestId, 400, "bad chunk crc", {});
            return true;
        }
        if (err == ESP_ERR_INVALID_ARG) {
            iot.respondRpc(requestId, 400, "bad seq", {});
            return true;
        }
        if (err != ESP_OK) {
            iot.respondRpc(requestId, 500, "chunk failed", {});
            return true;
        }
        iot.respondRpc(requestId, 0, "ok", {});
        return true;
    }

    if (action == "source-abort") {
        (void)sourceAbort();
        iot.respondRpc(requestId, 0, "ok", {});
        return true;
    }

    const esp_err_t err = sourceEnd();
    if (err == ESP_ERR_INVALID_CRC) {
        iot.respondRpc(requestId, 400, "bad file crc", {});
        return true;
    }
    if (err == ESP_ERR_INVALID_SIZE) {
        iot.respondRpc(requestId, 400, "size mismatch", {});
        return true;
    }
    if (err != ESP_OK) {
        iot.respondRpc(requestId, 500, "end failed", {});
        return true;
    }
    softRestartLuaIfRunning();
    iot.respondRpc(requestId, 0, "ok", {});
    return true;
}

} // namespace embed::lua
