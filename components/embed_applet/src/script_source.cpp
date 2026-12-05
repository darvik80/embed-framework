#include "embed_applet/script_source.hpp"
#include "embed_applet/modules.hpp"

#include "embed/crypto.hpp"

#include "cJSON.h"
#include "esp_log.h"
#include "mbedtls/base64.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace embed::script {

static constexpr char TAG[] = "ScriptSource";

namespace {

struct UploadSession {
    bool active = false;
    char name[16]{};
    char lang[8]{};
    char path[96]{};
    size_t size = 0;
    size_t received = 0;
    char sha256Hex[65]{};
    uint8_t expect[32]{};
};

UploadSession g_up{};

bool hexToBytes(std::string_view hex, uint8_t* out, size_t outLen)
{
    if (hex.size() != outLen * 2) {
        return false;
    }
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < outLen; ++i) {
        const int hi = nib(hex[i * 2]);
        const int lo = nib(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

std::string bytesToHex(const uint8_t* dig, size_t n)
{
    static const char* kHex = "0123456789abcdef";
    std::string out(n * 2, '0');
    for (size_t i = 0; i < n; ++i) {
        out[i * 2] = kHex[dig[i] >> 4];
        out[i * 2 + 1] = kHex[dig[i] & 0xf];
    }
    return out;
}

bool b64Encode(const uint8_t* in, size_t inLen, std::string& out)
{
    size_t olen = 0;
    mbedtls_base64_encode(nullptr, 0, &olen, in, inLen);
    out.assign(olen, '\0');
    if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(out.data()), out.size(), &olen, in,
                              inLen) != 0) {
        out.clear();
        return false;
    }
    out.resize(olen);
    return true;
}

bool b64Decode(std::string_view in, std::vector<uint8_t>& out)
{
    size_t olen = 0;
    mbedtls_base64_decode(nullptr, 0, &olen, reinterpret_cast<const unsigned char*>(in.data()),
                          in.size());
    out.resize(olen);
    if (out.empty() && in.empty()) {
        return true;
    }
    const int rc =
        mbedtls_base64_decode(out.data(), out.size(), &olen,
                              reinterpret_cast<const unsigned char*>(in.data()), in.size());
    if (rc != 0) {
        out.clear();
        return false;
    }
    out.resize(olen);
    return true;
}

bool langSupported(std::string_view lang)
{
#if EMBED_APPLET_HAS_LUA
    if (lang == "lua") {
        return true;
    }
#endif
#if EMBED_APPLET_HAS_WASM
    if (lang == "wasm") {
        return true;
    }
#endif
    return false;
}

const char* artifactName(std::string_view lang)
{
    return lang == "wasm" ? "main.wasm" : "main.lua";
}

bool detectInstalledLang(std::string_view name, std::string& lang, char* artPath, size_t artPathLen)
{
    char base[64];
    std::snprintf(base, sizeof(base), "%s/%.*s", applet::kAppsDir, static_cast<int>(name.size()),
                  name.data());
#if EMBED_APPLET_HAS_LUA
    std::snprintf(artPath, artPathLen, "%s/main.lua", base);
    struct stat st {};
    if (stat(artPath, &st) == 0 && S_ISREG(st.st_mode)) {
        lang = "lua";
        return true;
    }
#endif
#if EMBED_APPLET_HAS_WASM
    std::snprintf(artPath, artPathLen, "%s/main.wasm", base);
    struct stat st2 {};
    if (stat(artPath, &st2) == 0 && S_ISREG(st2.st_mode)) {
        lang = "wasm";
        return true;
    }
#endif
    return false;
}

bool fileSha256(const char* path, uint8_t dig[32], size_t& sizeOut)
{
    FILE* f = std::fopen(path, "rb");
    if (!f) {
        return false;
    }
    embed::crypto::Sha256 sha;
    uint8_t buf[512];
    sizeOut = 0;
    while (true) {
        const size_t n = std::fread(buf, 1, sizeof(buf), f);
        if (n == 0) {
            break;
        }
        sha.update(buf, n);
        sizeOut += n;
    }
    std::fclose(f);
    return sha.finish(dig);
}

void clearUpload()
{
    if (g_up.active && g_up.path[0]) {
        std::remove(g_up.path);
    }
    g_up = {};
}

} // namespace

applet::OpResult sourceGet(std::string_view name, size_t offset, size_t maxBytes)
{
#if !EMBED_APPLET_HAS_LUA && !EMBED_APPLET_HAS_WASM
    return {404, "scripts not built", {}};
#else
    if (!applet::isValidName(name)) {
        return {400, "invalid name", {}};
    }
    if (name == "lua" || name == "wasm") {
        return {409, "cannot install builtin", {}};
    }
    if (maxBytes == 0 || maxBytes > kSourceChunkBytes) {
        maxBytes = kSourceChunkBytes;
    }

    std::string lang;
    char artPath[96];
    if (!detectInstalledLang(name, lang, artPath, sizeof(artPath))) {
        return {404, "not installed", {}};
    }

    uint8_t dig[32]{};
    size_t total = 0;
    if (!fileSha256(artPath, dig, total)) {
        return {500, "storage write failed", {}};
    }
    if (offset > total) {
        return {400, "bad value", {}};
    }

    FILE* f = std::fopen(artPath, "rb");
    if (!f) {
        return {500, "storage write failed", {}};
    }
    if (std::fseek(f, static_cast<long>(offset), SEEK_SET) != 0) {
        std::fclose(f);
        return {400, "bad value", {}};
    }
    std::vector<uint8_t> chunk(maxBytes);
    const size_t n = std::fread(chunk.data(), 1, maxBytes, f);
    std::fclose(f);
    chunk.resize(n);

    std::string b64;
    if (!b64Encode(chunk.data(), chunk.size(), b64)) {
        return {500, "storage write failed", {}};
    }

    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", std::string(name).c_str());
    cJSON_AddStringToObject(o, "lang", lang.c_str());
    cJSON_AddStringToObject(o, "encoding", "base64");
    cJSON_AddNumberToObject(o, "size", static_cast<double>(total));
    cJSON_AddStringToObject(o, "sha256", bytesToHex(dig, 32).c_str());
    cJSON_AddNumberToObject(o, "offset", static_cast<double>(offset));
    cJSON_AddNumberToObject(o, "length", static_cast<double>(n));
    cJSON_AddBoolToObject(o, "eof", offset + n >= total);
    cJSON_AddStringToObject(o, "content", b64.c_str());

    if (offset == 0) {
        char manPath[96];
        std::snprintf(manPath, sizeof(manPath), "%s/%.*s/manifest.json", applet::kAppsDir,
                      static_cast<int>(name.size()), name.data());
        FILE* mf = std::fopen(manPath, "rb");
        if (mf) {
            char buf[applet::kMaxConfigBytes + 1];
            const size_t mn = std::fread(buf, 1, sizeof(buf) - 1, mf);
            std::fclose(mf);
            buf[mn] = 0;
            if (cJSON* man = cJSON_Parse(buf)) {
                cJSON_AddItemToObject(o, "manifest", man);
            }
        }
    }

    char* printed = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    std::string data = printed ? printed : "{}";
    free(printed);
    return {0, "ok", std::move(data)};
#endif
}

applet::OpResult sourceBegin(std::string_view name, std::string_view lang, size_t size,
                             std::string_view sha256Hex)
{
#if !EMBED_APPLET_HAS_LUA && !EMBED_APPLET_HAS_WASM
    return {404, "scripts not built", {}};
#else
    if (!applet::isValidName(name) || !langSupported(lang)) {
        return {400, "invalid name", {}};
    }
    if (name == "lua" || name == "wasm") {
        return {409, "cannot install builtin", {}};
    }
    if (size == 0 || size > applet::kMaxScriptBytes || sha256Hex.size() != 64) {
        return {400, "bad value", {}};
    }
    uint8_t expect[32]{};
    if (!hexToBytes(sha256Hex, expect, 32)) {
        return {400, "bad value", {}};
    }

    auto& rt = applet::Runtime::instance();
    if (!rt.storageMounted()) {
        return {500, "storage not mounted", {}};
    }
    if (applet::Applet* a = rt.find(name)) {
        if (a->kind() == applet::Kind::Builtin) {
            return {409, "cannot install builtin", {}};
        }
        if (a->state() == applet::State::Running) {
            return {409, "stop applet before install", {}};
        }
    }
    if (g_up.active) {
        return {503, "applet runtime busy", {}};
    }

    clearUpload();
    g_up.active = true;
    std::snprintf(g_up.name, sizeof(g_up.name), "%.*s", static_cast<int>(name.size()), name.data());
    std::snprintf(g_up.lang, sizeof(g_up.lang), "%.*s", static_cast<int>(lang.size()), lang.data());
    g_up.size = size;
    g_up.received = 0;
    std::memcpy(g_up.expect, expect, sizeof(expect));
    std::snprintf(g_up.sha256Hex, sizeof(g_up.sha256Hex), "%.*s", static_cast<int>(sha256Hex.size()),
                  sha256Hex.data());

    mkdir(applet::kAppsDir, 0775);
    char dir[80];
    std::snprintf(dir, sizeof(dir), "%s/%s", applet::kAppsDir, g_up.name);
    mkdir(dir, 0775);
    // Short temp name: works even if FAT LFN is off (8.3).
    std::snprintf(g_up.path, sizeof(g_up.path), "%s/UPLOAD.TMP", dir);
    std::remove(g_up.path);
    // Touch-create to prove the volume is writable before chunks arrive.
    FILE* f = std::fopen(g_up.path, "wb");
    if (!f) {
        ESP_LOGE(TAG, "fopen(%s) failed errno=%d", g_up.path, errno);
        clearUpload();
        return {500, "storage write failed", {}};
    }
    std::fclose(f);
    ESP_LOGI(TAG, "source-begin %s lang=%s size=%u path=%s", g_up.name, g_up.lang,
             static_cast<unsigned>(size), g_up.path);
    return {0, "ok", "{\"stage\":\"upload\"}"};
#endif
}

applet::OpResult sourceChunk(std::string_view name, size_t offset, std::string_view dataB64)
{
#if !EMBED_APPLET_HAS_LUA && !EMBED_APPLET_HAS_WASM
    return {404, "scripts not built", {}};
#else
    if (!g_up.active || name != g_up.name) {
        return {404, "not installed", {}};
    }
    if (offset != g_up.received) {
        return {400, "bad value", {}};
    }
    std::vector<uint8_t> raw;
    if (!b64Decode(dataB64, raw)) {
        return {400, "bad value", {}};
    }
    if (raw.size() > kSourceChunkBytes) {
        return {400, "bad value", {}};
    }
    if (g_up.received + raw.size() > g_up.size) {
        return {400, "size mismatch", {}};
    }
    // Prefer r+b+seek for encrypted FAT; plain "ab" has been flaky on WL volumes.
    FILE* f = std::fopen(g_up.path, g_up.received == 0 ? "wb" : "r+b");
    if (!f) {
        ESP_LOGE(TAG, "chunk fopen(%s) errno=%d", g_up.path, errno);
        return {500, "storage write failed", {}};
    }
    if (g_up.received != 0 && std::fseek(f, static_cast<long>(g_up.received), SEEK_SET) != 0) {
        std::fclose(f);
        return {400, "bad value", {}};
    }
    const bool ok = std::fwrite(raw.data(), 1, raw.size(), f) == raw.size();
    std::fflush(f);
    std::fclose(f);
    if (!ok) {
        ESP_LOGE(TAG, "chunk fwrite failed at offset %u", static_cast<unsigned>(offset));
        return {500, "storage write failed", {}};
    }
    g_up.received += raw.size();
    char data[96];
    std::snprintf(data, sizeof(data), "{\"offset\":%u,\"received\":%u,\"size\":%u}",
                  static_cast<unsigned>(offset), static_cast<unsigned>(g_up.received),
                  static_cast<unsigned>(g_up.size));
    return {0, "ok", data};
#endif
}

applet::OpResult sourceCommit(std::string_view name, std::string_view manifestJson)
{
#if !EMBED_APPLET_HAS_LUA && !EMBED_APPLET_HAS_WASM
    return {404, "scripts not built", {}};
#else
    if (!g_up.active || name != g_up.name) {
        return {404, "not installed", {}};
    }
    if (g_up.received != g_up.size) {
        return {400, "size mismatch", {}};
    }

    uint8_t dig[32]{};
    size_t sz = 0;
    if (!fileSha256(g_up.path, dig, sz)) {
        ESP_LOGE(TAG, "commit: cannot hash %s", g_up.path);
        clearUpload();
        return {500, "storage write failed", {}};
    }
    if (sz != g_up.size) {
        ESP_LOGE(TAG, "commit: size %u != %u", static_cast<unsigned>(sz),
                 static_cast<unsigned>(g_up.size));
        clearUpload();
        return {400, "size mismatch", {}};
    }
    if (std::memcmp(dig, g_up.expect, 32) != 0) {
        const std::string got = bytesToHex(dig, 32);
        ESP_LOGE(TAG, "commit: sha got=%s expect=%s size=%u", got.c_str(), g_up.sha256Hex,
                 static_cast<unsigned>(sz));
        // Keep detail in message — some platform paths drop error `data`.
        static char msg[140];
        std::snprintf(msg, sizeof(msg), "sha256 mismatch got=%s", got.c_str());
        clearUpload();
        return {422, msg, {}};
    }

    char dir[80];
    std::snprintf(dir, sizeof(dir), "%s/%s", applet::kAppsDir, g_up.name);
    char finalPath[96];
    std::snprintf(finalPath, sizeof(finalPath), "%s/%s", dir, artifactName(g_up.lang));
    std::remove(finalPath);
    if (std::rename(g_up.path, finalPath) != 0) {
        clearUpload();
        return {500, "storage write failed", {}};
    }
    g_up.path[0] = 0;

    if (!manifestJson.empty()) {
        if (manifestJson.size() > 4096) {
            clearUpload();
            return {400, "bad value", {}};
        }
        char manPath[96];
        std::snprintf(manPath, sizeof(manPath), "%s/manifest.json", dir);
        FILE* mf = std::fopen(manPath, "wb");
        if (!mf) {
            clearUpload();
            return {500, "storage write failed", {}};
        }
        const bool ok =
            std::fwrite(manifestJson.data(), 1, manifestJson.size(), mf) == manifestJson.size();
        std::fclose(mf);
        if (!ok) {
            clearUpload();
            return {500, "storage write failed", {}};
        }
    }

    // Remove the other language artifact if switching lang.
    char other[96];
    std::snprintf(other, sizeof(other), "%s/%s", dir,
                  std::strcmp(g_up.lang, "wasm") == 0 ? "main.lua" : "main.wasm");
    std::remove(other);

    auto& rt = applet::Runtime::instance();
    if (rt.find(g_up.name)) {
        (void)rt.erase(g_up.name);
    }
    if (!rt.adoptScript(g_up.name)) {
        ESP_LOGW(TAG, "commit wrote %s but adopt failed", g_up.name);
    }
    rt.notifyChanged();

    const std::string committedName = g_up.name;
    clearUpload();
    char data[80];
    std::snprintf(data, sizeof(data), "{\"name\":\"%s\",\"stage\":\"done\"}", committedName.c_str());
    return {0, "ok", data};
#endif
}

applet::OpResult sourceAbort(std::string_view name)
{
    if (!g_up.active) {
        return {0, "ok", {}};
    }
    if (!name.empty() && name != g_up.name) {
        return {404, "not installed", {}};
    }
    clearUpload();
    return {0, "ok", {}};
}

} // namespace embed::script
