#include "embed_script_lua/install.hpp"
#include "embed_script_lua/lua_applet.hpp"

#include "embed/crypto.hpp"
#include "embed_applet/runtime.hpp"

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace embed::script {

static constexpr char TAG[] = "AppletInstall";

namespace {

InstallJob g_job{};
bool g_busy = false;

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

bool downloadToFile(const char* url, const char* path, size_t expectedSize,
                    uint8_t shaOut[32], InstallJob& job)
{
    FILE* f = std::fopen(path, "wb");
    if (!f) {
        job.error = "storage write failed";
        return false;
    }

    embed::crypto::Sha256 sha;
    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.timeout_ms = 30000;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        std::fclose(f);
        job.error = "download failed";
        return false;
    }
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        std::fclose(f);
        job.error = "download failed";
        return false;
    }
    (void)esp_http_client_fetch_headers(client);
    const int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        std::fclose(f);
        job.error = "download failed";
        return false;
    }

    uint8_t buf[1024];
    size_t total = 0;
    while (!job.abort) {
        const int n = esp_http_client_read(client, reinterpret_cast<char*>(buf), sizeof(buf));
        if (n < 0) {
            job.error = "download failed";
            break;
        }
        if (n == 0) {
            break;
        }
        if (std::fwrite(buf, 1, static_cast<size_t>(n), f) != static_cast<size_t>(n)) {
            job.error = "storage write failed";
            break;
        }
        sha.update(buf, static_cast<size_t>(n));
        total += static_cast<size_t>(n);
        if (expectedSize > 0) {
            job.progress = static_cast<int>((total * 100) / expectedSize);
            if (job.progress > 99) {
                job.progress = 99;
            }
        }
        if (total > applet::kMaxScriptBytes) {
            job.error = "size mismatch";
            break;
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    std::fclose(f);

    if (job.abort) {
        job.error = "aborted";
        std::remove(path);
        return false;
    }
    if (!job.error.empty()) {
        std::remove(path);
        return false;
    }
    if (expectedSize > 0 && total != expectedSize) {
        job.error = "size mismatch";
        std::remove(path);
        return false;
    }
    if (!sha.finish(shaOut)) {
        job.error = "sha256 mismatch";
        std::remove(path);
        return false;
    }
    return true;
}

bool shaMatches(const uint8_t dig[32], std::string_view hex)
{
    uint8_t expect[32];
    if (!hexToBytes(hex, expect, 32)) {
        return false;
    }
    return std::memcmp(dig, expect, 32) == 0;
}

#if defined(CONFIG_EMBED_APPLET_REQUIRE_SIGNATURE) && CONFIG_EMBED_APPLET_REQUIRE_SIGNATURE
bool verifyEcdsa(std::string_view kid, std::string_view sigB64, const uint8_t dig[32],
                 std::string& err)
{
    (void)kid;
    // No platform keys embedded yet → unknown kid.
    err = "unknown kid";
    (void)sigB64;
    (void)dig;
    return false;
}
#endif

void rmdirRecursive(const char* path)
{
    DIR* dir = opendir(path);
    if (!dir) {
        std::remove(path);
        return;
    }
    while (dirent* ent = readdir(dir)) {
        if (!std::strcmp(ent->d_name, ".") || !std::strcmp(ent->d_name, "..")) {
            continue;
        }
        char child[288];
        std::snprintf(child, sizeof(child), "%.200s/%.64s", path, ent->d_name);
        struct stat st {};
        if (stat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
            rmdirRecursive(child);
        } else {
            std::remove(child);
        }
    }
    closedir(dir);
    rmdir(path);
}

void installTask(void* arg)
{
    auto* req = static_cast<InstallRequest*>(arg);
    InstallJob& job = g_job;
    job.stage = "download";
    job.progress = 0;
    job.error.clear();

    char tmpDir[96];
    std::snprintf(tmpDir, sizeof(tmpDir), "%s/.tmp-%s", applet::kAppsDir, req->name.c_str());
    rmdirRecursive(tmpDir);
    mkdir(applet::kAppsDir, 0775);
    mkdir(tmpDir, 0775);

    char luaPath[128];
    std::snprintf(luaPath, sizeof(luaPath), "%s/main.lua", tmpDir);
    uint8_t dig[32]{};
    if (!downloadToFile(req->url.c_str(), luaPath, req->size, dig, job)) {
        job.stage = "failed";
        job.progress = 0;
        g_busy = false;
        delete req;
        vTaskDelete(nullptr);
        return;
    }

    job.stage = "verify";
    job.progress = 100;
    if (!shaMatches(dig, req->sha256Hex)) {
        job.stage = "failed";
        job.error = "sha256 mismatch";
        rmdirRecursive(tmpDir);
        g_busy = false;
        delete req;
        vTaskDelete(nullptr);
        return;
    }

#if defined(CONFIG_EMBED_APPLET_REQUIRE_SIGNATURE) && CONFIG_EMBED_APPLET_REQUIRE_SIGNATURE
    if (!verifyEcdsa(req->kid, req->signatureB64, dig, job.error)) {
        if (job.error.empty()) {
            job.error = "signature invalid";
        }
        job.stage = "failed";
        rmdirRecursive(tmpDir);
        g_busy = false;
        delete req;
        vTaskDelete(nullptr);
        return;
    }
#else
    (void)req->signatureB64;
    (void)req->kid;
#endif

    if (!req->manifestUrl.empty()) {
        char manPath[128];
        std::snprintf(manPath, sizeof(manPath), "%s/manifest.json", tmpDir);
        uint8_t mdig[32]{};
        if (!downloadToFile(req->manifestUrl.c_str(), manPath, 0, mdig, job)) {
            job.stage = "failed";
            rmdirRecursive(tmpDir);
            g_busy = false;
            delete req;
            vTaskDelete(nullptr);
            return;
        }
        if (!req->manifestSha256Hex.empty() && !shaMatches(mdig, req->manifestSha256Hex)) {
            job.stage = "failed";
            job.error = "sha256 mismatch";
            rmdirRecursive(tmpDir);
            g_busy = false;
            delete req;
            vTaskDelete(nullptr);
            return;
        }
    }

    job.stage = "write";
    char finalDir[96];
    std::snprintf(finalDir, sizeof(finalDir), "%s/%s", applet::kAppsDir, req->name.c_str());
    // Keep old until rename of tmp succeeds: move aside then replace.
    char bakDir[112];
    std::snprintf(bakDir, sizeof(bakDir), "%s/%s.bak", applet::kAppsDir, req->name.c_str());
    rmdirRecursive(bakDir);
    rename(finalDir, bakDir);
    if (rename(tmpDir, finalDir) != 0) {
        rename(bakDir, finalDir);
        job.stage = "failed";
        job.error = "storage write failed";
        rmdirRecursive(tmpDir);
        g_busy = false;
        delete req;
        vTaskDelete(nullptr);
        return;
    }
    rmdirRecursive(bakDir);

    auto& rt = applet::Runtime::instance();
    if (auto* existing = rt.find(req->name)) {
        if (existing->kind() == applet::Kind::Script && existing->state() != applet::State::Running) {
            // Replace meta by destroy/re-adopt is not available for scripts via destroy;
            // script stays; reload meta on next start.
            if (auto* lua = dynamic_cast<LuaApplet*>(existing)) {
                lua->reloadMeta();
            }
        }
    } else if (auto script = LuaApplet::fromInstalled(req->name)) {
        rt.adopt(std::move(script));
    }

    job.stage = "done";
    job.progress = 100;
    job.error.clear();
    rt.notifyChanged();
    g_busy = false;
    delete req;
    vTaskDelete(nullptr);
}

} // namespace

applet::OpResult startInstall(const InstallRequest& req)
{
    if (!applet::isValidName(req.name)) {
        return {400, "invalid name", {}};
    }
    if (req.url.empty() || req.sha256Hex.size() != 64) {
        return {400, "invalid name", {}};
    }
    if (req.size == 0 || req.size > applet::kMaxScriptBytes) {
        return {400, "bad value", {}};
    }
    if (g_busy) {
        return {503, "applet runtime busy", {}};
    }
    auto& rt = applet::Runtime::instance();
    if (applet::Applet* a = rt.find(req.name)) {
        if (a->kind() == applet::Kind::Builtin) {
            return {409, "cannot install builtin", {}};
        }
        if (a->state() == applet::State::Running) {
            return {409, "stop applet before install", {}};
        }
    }
    if (!rt.storageMounted()) {
        return {500, "storage write failed", {}};
    }

    g_busy = true;
    g_job = {};
    g_job.id = std::string("install-") + req.name + "-1";
    g_job.name = req.name;
    g_job.stage = "download";
    g_job.progress = 0;

    auto* heapReq = new InstallRequest(req);
    if (xTaskCreate(installTask, "applet_inst", 8192, heapReq, 5, nullptr) != pdPASS) {
        delete heapReq;
        g_busy = false;
        return {409, "out of memory", {}};
    }

    char data[96];
    std::snprintf(data, sizeof(data), "{\"job\":\"%s\"}", g_job.id.c_str());
    return {202, "accepted", data};
}

applet::OpResult installStatus(std::string_view jobId)
{
    if (jobId.empty() || jobId != g_job.id) {
        return {404, "not installed", {}};
    }
    char data[256];
    std::snprintf(data, sizeof(data),
                  "{\"job\":\"%s\",\"stage\":\"%s\",\"progress\":%d,\"error\":%s%s%s}",
                  g_job.id.c_str(), g_job.stage.c_str(), g_job.progress,
                  g_job.error.empty() ? "null" : "\"",
                  g_job.error.empty() ? "" : g_job.error.c_str(),
                  g_job.error.empty() ? "" : "\"");
    return {0, "ok", data};
}

applet::OpResult installAbort(std::string_view jobId)
{
    if (jobId.empty() || jobId != g_job.id) {
        return {404, "not installed", {}};
    }
    g_job.abort = true;
    return {0, "ok", {}};
}

applet::OpResult removeScript(std::string_view name)
{
    if (!applet::isValidName(name)) {
        return {400, "invalid name", {}};
    }
    auto& rt = applet::Runtime::instance();
    applet::Applet* a = rt.find(name);
    if (!a || a->kind() != applet::Kind::Script) {
        return {404, "not installed", {}};
    }
    if (a->state() == applet::State::Running) {
        return {409, "stop applet before remove", {}};
    }
    (void)a->stop();
    char dir[96];
    std::snprintf(dir, sizeof(dir), "%s/%.*s", applet::kAppsDir, static_cast<int>(name.size()),
                  name.data());
    rmdirRecursive(dir);
    return rt.erase(name);
}

} // namespace embed::script

