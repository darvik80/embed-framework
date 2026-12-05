#include "embed_wasm/wasm_applet.hpp"
#include "embed_applet/script_host.hpp"

#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>

extern "C" {
#include "wasm3.h"
}

namespace embed::script {

static constexpr char TAG[] = "WasmApplet";

namespace {

m3ApiRawFunction(host_log)
{
    m3ApiGetArg(int32_t, level)
    m3ApiGetArg(int32_t, ptr)
    m3ApiGetArg(int32_t, len)
    if (!_mem || len <= 0 || ptr < 0) {
        m3ApiSuccess();
    }
    char buf[192];
    const size_t n = static_cast<size_t>(len) < sizeof(buf) - 1 ? static_cast<size_t>(len)
                                                                : sizeof(buf) - 1;
    std::memcpy(buf, static_cast<const uint8_t*>(_mem) + ptr, n);
    buf[n] = 0;
    if (auto& h = hostHooks(); h.log) {
        h.log(level, buf);
    } else {
        ESP_LOGI(TAG, "%s", buf);
    }
    m3ApiSuccess();
}

m3ApiRawFunction(host_delay_ms)
{
    m3ApiGetArg(int32_t, ms)
    if (ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(static_cast<uint32_t>(ms)));
    }
    m3ApiSuccess();
}

bool copyGuestStr(void* mem, int32_t ptr, int32_t len, char* out, size_t outCap)
{
    if (!mem || !out || outCap == 0 || len <= 0 || ptr < 0) {
        if (out && outCap) {
            out[0] = 0;
        }
        return false;
    }
    const size_t n = static_cast<size_t>(len) < outCap - 1 ? static_cast<size_t>(len) : outCap - 1;
    std::memcpy(out, static_cast<const uint8_t*>(mem) + ptr, n);
    out[n] = 0;
    return true;
}

m3ApiRawFunction(host_publish_telemetry)
{
    m3ApiGetArg(int32_t, keyPtr)
    m3ApiGetArg(int32_t, keyLen)
    m3ApiGetArg(double, value)
    char key[64];
    if (copyGuestStr(_mem, keyPtr, keyLen, key, sizeof(key))) {
        if (auto& h = hostHooks(); h.publishTelemetry) {
            h.publishTelemetry(key, value);
        }
    }
    m3ApiSuccess();
}

m3ApiRawFunction(host_publish_telemetry_str)
{
    m3ApiGetArg(int32_t, keyPtr)
    m3ApiGetArg(int32_t, keyLen)
    m3ApiGetArg(int32_t, valPtr)
    m3ApiGetArg(int32_t, valLen)
    char key[64];
    char val[192];
    if (copyGuestStr(_mem, keyPtr, keyLen, key, sizeof(key)) &&
        copyGuestStr(_mem, valPtr, valLen, val, sizeof(val))) {
        if (auto& h = hostHooks(); h.publishTelemetryStr) {
            h.publishTelemetryStr(key, val);
        }
    }
    m3ApiSuccess();
}

m3ApiRawFunction(host_report_attr)
{
    m3ApiGetArg(int32_t, keyPtr)
    m3ApiGetArg(int32_t, keyLen)
    m3ApiGetArg(int32_t, valPtr)
    m3ApiGetArg(int32_t, valLen)
    char key[64];
    char val[192];
    if (copyGuestStr(_mem, keyPtr, keyLen, key, sizeof(key)) &&
        copyGuestStr(_mem, valPtr, valLen, val, sizeof(val))) {
        if (auto& h = hostHooks(); h.reportAttr) {
            h.reportAttr(key, val);
        }
    }
    m3ApiSuccess();
}

bool loadFile(const char* path, std::vector<uint8_t>& out)
{
    FILE* f = std::fopen(path, "rb");
    if (!f) {
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > static_cast<long>(applet::kMaxScriptBytes)) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    const bool ok = std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

} // namespace

WasmApplet::WasmApplet(std::string name) : name_(std::move(name))
{
    reloadMeta();
}

WasmApplet::~WasmApplet()
{
    (void)stop();
}

std::unique_ptr<WasmApplet> WasmApplet::fromInstalled(std::string_view name)
{
    if (!applet::isValidName(name)) {
        return nullptr;
    }
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%.*s/main.wasm", applet::kAppsDir,
                  static_cast<int>(name.size()), name.data());
    struct stat st {};
    if (stat(path, &st) != 0) {
        return nullptr;
    }
    return std::make_unique<WasmApplet>(std::string(name));
}

void WasmApplet::reloadMeta()
{
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%s/manifest.json", applet::kAppsDir, name_.c_str());
    FILE* f = std::fopen(path, "rb");
    if (!f) {
        return;
    }
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 4096) {
        std::fclose(f);
        return;
    }
    std::string buf(static_cast<size_t>(sz), '\0');
    if (std::fread(buf.data(), 1, buf.size(), f) != buf.size()) {
        std::fclose(f);
        return;
    }
    std::fclose(f);
    cJSON* root = cJSON_Parse(buf.c_str());
    if (!root) {
        return;
    }
    if (const cJSON* v = cJSON_GetObjectItem(root, "version"); cJSON_IsString(v)) {
        version_ = v->valuestring;
    }
    if (const cJSON* t = cJSON_GetObjectItem(root, "title"); cJSON_IsString(t)) {
        title_ = t->valuestring;
    }
    cJSON_Delete(root);

    std::snprintf(path, sizeof(path), "%s/%s/config.json", applet::kAppsDir, name_.c_str());
    f = std::fopen(path, "rb");
    if (!f) {
        return;
    }
    std::fseek(f, 0, SEEK_END);
    sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz > 0 && sz <= static_cast<long>(applet::kMaxConfigBytes)) {
        configJson_.assign(static_cast<size_t>(sz), '\0');
        if (std::fread(configJson_.data(), 1, configJson_.size(), f) != configJson_.size()) {
            configJson_.clear();
        }
    }
    std::fclose(f);
}

std::string WasmApplet::manifestJson() const
{
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "kind", "script");
    cJSON_AddStringToObject(o, "lang", "wasm");
    cJSON_AddStringToObject(o, "version", version_.c_str());
    cJSON_AddStringToObject(o, "title", title_.empty() ? name_.c_str() : title_.c_str());
    cJSON_AddNumberToObject(o, "abi", 1);
    char* printed = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    std::string out = printed ? printed : "{}";
    free(printed);
    return out;
}

std::string WasmApplet::configJson() const { return configJson_; }

esp_err_t WasmApplet::setConfig(std::string_view json)
{
    if (json.size() > applet::kMaxConfigBytes) {
        return ESP_ERR_INVALID_SIZE;
    }
    configJson_.assign(json);
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%s/config.json", applet::kAppsDir, name_.c_str());
    FILE* f = std::fopen(path, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    const bool ok = std::fwrite(configJson_.data(), 1, configJson_.size(), f) == configJson_.size();
    std::fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

void WasmApplet::teardown()
{
    if (runtime_) {
        m3_FreeRuntime(runtime_);
        runtime_ = nullptr;
    }
    // Module is owned by runtime in wasm3 after LoadModule; env owns free.
    module_ = nullptr;
    if (env_) {
        m3_FreeEnvironment(env_);
        env_ = nullptr;
    }
    wasmBytes_.clear();
    ramBytes_ = 0;
}

esp_err_t WasmApplet::start()
{
    if (state_ == applet::State::Running) {
        return ESP_OK;
    }
    stopReq_ = false;
    failReason_.clear();
    if (xTaskCreate(taskEntry, "wasm_applet", 8192, this, 4, &task_) != pdPASS) {
        failReason_ = "out of memory";
        state_ = applet::State::Failed;
        return ESP_ERR_NO_MEM;
    }
    state_ = applet::State::Running;
    return ESP_OK;
}

esp_err_t WasmApplet::stop()
{
    if (state_ != applet::State::Running && !task_) {
        state_ = applet::State::Stopped;
        return ESP_OK;
    }
    stopReq_ = true;
    for (int i = 0; i < 50 && task_; ++i) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (task_) {
        vTaskDelete(task_);
        task_ = nullptr;
    }
    teardown();
    state_ = applet::State::Stopped;
    return ESP_OK;
}

void WasmApplet::taskEntry(void* arg)
{
    static_cast<WasmApplet*>(arg)->run();
    static_cast<WasmApplet*>(arg)->task_ = nullptr;
    vTaskDelete(nullptr);
}

void WasmApplet::run()
{
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%s/main.wasm", applet::kAppsDir, name_.c_str());
    if (!loadFile(path, wasmBytes_)) {
        failReason_ = "load failed";
        state_ = applet::State::Failed;
        return;
    }

    env_ = m3_NewEnvironment();
    if (!env_) {
        failReason_ = "out of memory";
        state_ = applet::State::Failed;
        return;
    }
    runtime_ = m3_NewRuntime(env_, 8 * 1024, nullptr);
    if (!runtime_) {
        failReason_ = "out of memory";
        teardown();
        state_ = applet::State::Failed;
        return;
    }

    M3Result res = m3_ParseModule(env_, &module_, wasmBytes_.data(), wasmBytes_.size());
    if (res) {
        failReason_ = res;
        teardown();
        state_ = applet::State::Failed;
        return;
    }
    res = m3_LoadModule(runtime_, module_);
    if (res) {
        failReason_ = res;
        m3_FreeModule(module_);
        module_ = nullptr;
        teardown();
        state_ = applet::State::Failed;
        return;
    }

    // Optional host imports — ignore link errors when module has none.
    (void)m3_LinkRawFunction(module_, "env", "log", "v(iii)", &host_log);
    (void)m3_LinkRawFunction(module_, "env", "delay_ms", "v(i)", &host_delay_ms);
    (void)m3_LinkRawFunction(module_, "env", "publish_telemetry", "v(iiF)", &host_publish_telemetry);
    (void)m3_LinkRawFunction(module_, "env", "publish_telemetry_str", "v(iiii)",
                             &host_publish_telemetry_str);
    (void)m3_LinkRawFunction(module_, "env", "report_attr", "v(iiii)", &host_report_attr);

    IM3Function startFn = nullptr;
    IM3Function tickFn = nullptr;
    (void)m3_FindFunction(&startFn, runtime_, "start");
    (void)m3_FindFunction(&tickFn, runtime_, "tick");
    if (!startFn && !tickFn) {
        failReason_ = "no start/tick export";
        teardown();
        state_ = applet::State::Failed;
        return;
    }

    ramBytes_ = wasmBytes_.size() + 8 * 1024;
    if (startFn) {
        res = m3_CallV(startFn);
        if (res) {
            failReason_ = res;
            ESP_LOGE(TAG, "%s start: %s", name_.c_str(), res);
            teardown();
            state_ = applet::State::Failed;
            return;
        }
    }

    while (!stopReq_.load()) {
        if (tickFn) {
            res = m3_CallV(tickFn);
            if (res) {
                ESP_LOGW(TAG, "%s tick: %s", name_.c_str(), res);
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    teardown();
    state_ = applet::State::Stopped;
}

void registerWasmScriptAdopter(applet::Runtime& rt)
{
    rt.registerScriptAdopter([](applet::Runtime& runtime, std::string_view name) -> bool {
        auto script = WasmApplet::fromInstalled(name);
        if (!script) {
            return false;
        }
        ESP_LOGI(TAG, "adopt wasm %.*s", static_cast<int>(name.size()), name.data());
        return runtime.adopt(std::move(script));
    });
}

} // namespace embed::script
