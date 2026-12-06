#include "embed_lua/lua_source.hpp"

#include "esp_log.h"
#include "esp_rom_crc.h"
#include "sdkconfig.h"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>

namespace embed::lua {

static constexpr char TAG[] = "LuaSource";

#if defined(CONFIG_EMBED_LUA_SCRIPT_MAX)
static constexpr size_t kMax = CONFIG_EMBED_LUA_SCRIPT_MAX;
#else
static constexpr size_t kMax = kScriptMaxBytes;
#endif

namespace {

struct Tx {
    FILE* f = nullptr;
    size_t expected = 0;
    size_t got = 0;
    uint32_t crcExpect = 0;
    uint32_t crcState = 0; // esp_rom_crc32_le(0, …) == IEEE 802.3
    uint32_t nextSeq = 0;
    bool active = false;
};

Tx g_tx;

void ensureDir()
{
    mkdir("/storage", 0755);
    mkdir("/storage/apps", 0755);
    mkdir("/storage/apps/lua", 0755);
}

} // namespace

bool sourceTransferActive()
{
    return g_tx.active;
}

esp_err_t sourceAbort()
{
    if (g_tx.f) {
        std::fclose(g_tx.f);
        g_tx.f = nullptr;
        std::remove(kScriptPath);
    }
    g_tx = {};
    return ESP_OK;
}

esp_err_t sourceBegin(size_t size, uint32_t crc32Expected)
{
    if (size == 0 || size > kMax) {
        return ESP_ERR_INVALID_SIZE;
    }
    (void)sourceAbort();
    ensureDir();
    g_tx.f = std::fopen(kScriptPath, "wb");
    if (!g_tx.f) {
        ESP_LOGE(TAG, "open %s failed", kScriptPath);
        return ESP_FAIL;
    }
    g_tx.expected = size;
    g_tx.crcExpect = crc32Expected;
    g_tx.crcState = 0;
    g_tx.nextSeq = 0;
    g_tx.got = 0;
    g_tx.active = true;
    return ESP_OK;
}

esp_err_t sourceChunk(uint32_t seq, uint32_t chunkCrc, const uint8_t* data, size_t len)
{
    if (!g_tx.active || !g_tx.f) {
        return ESP_ERR_INVALID_STATE;
    }
    if (seq != g_tx.nextSeq) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0 || len > kChunkMax) {
        return ESP_ERR_INVALID_SIZE;
    }
    const uint32_t got = esp_rom_crc32_le(0, data, static_cast<uint32_t>(len));
    if (got != chunkCrc) {
        return ESP_ERR_INVALID_CRC;
    }
    if (g_tx.got + len > g_tx.expected) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (std::fwrite(data, 1, len, g_tx.f) != len) {
        return ESP_FAIL;
    }
    g_tx.crcState = esp_rom_crc32_le(g_tx.crcState, data, static_cast<uint32_t>(len));
    g_tx.got += len;
    ++g_tx.nextSeq;
    return ESP_OK;
}

esp_err_t sourceEnd()
{
    if (!g_tx.active || !g_tx.f) {
        return ESP_ERR_INVALID_STATE;
    }
    std::fclose(g_tx.f);
    g_tx.f = nullptr;
    g_tx.active = false;
    if (g_tx.got != g_tx.expected) {
        std::remove(kScriptPath);
        g_tx = {};
        return ESP_ERR_INVALID_SIZE;
    }
    if (g_tx.crcState != g_tx.crcExpect) {
        std::remove(kScriptPath);
        g_tx = {};
        return ESP_ERR_INVALID_CRC;
    }
    g_tx = {};
    ESP_LOGI(TAG, "stored %s", kScriptPath);
    return ESP_OK;
}

esp_err_t sourceGet(char* out, size_t cap, size_t* sizeOut, uint32_t* crcOut)
{
    if (!out || cap < 1) {
        return ESP_ERR_INVALID_ARG;
    }
    out[0] = '\0';
    if (sizeOut) {
        *sizeOut = 0;
    }
    if (crcOut) {
        *crcOut = 0;
    }

    FILE* f = std::fopen(kScriptPath, "rb");
    if (!f) {
        return ESP_OK; // empty script
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return ESP_FAIL;
    }
    const long sz = std::ftell(f);
    if (sz < 0) {
        std::fclose(f);
        return ESP_FAIL;
    }
    if (static_cast<size_t>(sz) > kSourceGetMaxBytes) {
        std::fclose(f);
        return ESP_ERR_INVALID_SIZE;
    }
    if (static_cast<size_t>(sz) + 1 > cap) {
        std::fclose(f);
        return ESP_ERR_NO_MEM;
    }
    std::rewind(f);
    const size_t n = std::fread(out, 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    out[n] = '\0';
    if (sizeOut) {
        *sizeOut = n;
    }
    if (crcOut) {
        *crcOut = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t*>(out), static_cast<uint32_t>(n));
    }
    return ESP_OK;
}

} // namespace embed::lua
