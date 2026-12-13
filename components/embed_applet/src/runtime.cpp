#include "embed_applet/runtime.hpp"
#include "embed_applet/console_service.hpp"
#include "embed_applet/modules.hpp"

#include "embed/registry.hpp"
#include "embed_core/nvs_store.hpp"

#include "cJSON.h"
#include "esp_log.h"

#include <cstdlib>
#include <cstring>

namespace embed::applet {

static constexpr char TAG[] = "app";
static constexpr char kNvsNs[] = "applets";
static constexpr char kNvsAutostart[] = "autostart"; // comma-separated names

Runtime& Runtime::instance()
{
    static Runtime rt;
    return rt;
}

void Runtime::setReportCallback(ReportFn fn, void* ctx)
{
    reportFn_ = fn;
    reportCtx_ = ctx;
}

void Runtime::notifyChanged()
{
    if (reportFn_) {
        reportFn_(reportCtx_);
    }
}

esp_err_t Runtime::mountStorage()
{
    const esp_err_t err = mountSpiffsStorage();
    storageMounted_ = (err == ESP_OK);
    return err;
}

bool Runtime::addCapability(const CapabilityDef& def)
{
    return registry_.add(def);
}

Capability* Runtime::resolve(const CapabilityDef& def) const
{
    return def.resolve ? def.resolve() : nullptr;
}

CapabilityInfo Runtime::infoOf(const CapabilityDef& def) const
{
    switch (def.backend) {
    case Backend::Service: {
        const Capability* c = resolve(def);
        return c ? CapabilityInfo{c->state(), c->ramBytes()} : CapabilityInfo{};
    }
    case Backend::Console: {
        auto* console = ServiceRegistry::instance().getService<ConsoleService>();
        const bool on =
            console && (def.rpcFrontend ? console->rpcEnabled() : console->uartEnabled());
        return {on ? State::Running : State::Stopped, on ? def.ramHint : 0};
    }
    case Backend::Transport: {
        const bool on = tx_.started() && std::strcmp(def.name, tx_.active()) == 0;
        return {on ? State::Running : State::Stopped, on ? def.ramHint : 0};
    }
    }
    return {};
}

CapabilityInfo Runtime::infoThunk(const CapabilityDef& def, const void* ctx)
{
    return static_cast<const Runtime*>(ctx)->infoOf(def);
}

esp_err_t Runtime::startCapability(const CapabilityDef& def)
{
    switch (def.backend) {
    case Backend::Service: {
        Capability* c = resolve(def);
        return c ? c->enable() : ESP_ERR_INVALID_STATE;
    }
    case Backend::Console: {
        auto* console = ServiceRegistry::instance().getService<ConsoleService>();
        if (!console) {
            return ESP_ERR_INVALID_STATE;
        }
        if (def.rpcFrontend) {
            console->enableRpc();
            return ESP_OK;
        }
        return console->enableUart();
    }
    case Backend::Transport:
        tx_.setStarted(true);
        return ESP_OK;
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t Runtime::stopCapability(const CapabilityDef& def)
{
    switch (def.backend) {
    case Backend::Service: {
        Capability* c = resolve(def);
        if (!c) {
            return ESP_ERR_INVALID_STATE;
        }
        c->disable();
        return ESP_OK;
    }
    case Backend::Console: {
        auto* console = ServiceRegistry::instance().getService<ConsoleService>();
        if (!console) {
            return ESP_ERR_INVALID_STATE;
        }
        if (def.rpcFrontend) {
            console->disableRpc();
        } else {
            console->disableUart();
        }
        return ESP_OK;
    }
    case Backend::Transport:
        tx_.setStarted(false);
        return ESP_OK;
    }
    return ESP_ERR_INVALID_STATE;
}

const CapabilityDef* Runtime::find(std::string_view name) const
{
    return registry_.find(name);
}

State Runtime::stateOf(std::string_view name) const
{
    const auto* d = find(name);
    return d ? infoOf(*d).state : State::Stopped;
}

bool Runtime::isRunning(std::string_view name) const
{
    return stateOf(name) == State::Running;
}

size_t Runtime::ramOf(const CapabilityDef& def) const
{
    return infoOf(def).ram;
}

uint8_t Runtime::refsOf(const CapabilityDef& def) const
{
    return registry_.refsOf(def.name, &infoThunk, this);
}

std::string Runtime::manifestJson(const CapabilityDef& def) const
{
    return def.manifestFn ? def.manifestFn() : std::string{};
}

std::string Runtime::configJson(const CapabilityDef& def) const
{
    const Capability* c = resolve(def);
    return c ? c->configJson() : std::string{};
}

esp_err_t Runtime::setConfig(const CapabilityDef& def, std::string_view json)
{
    Capability* c = resolve(def);
    return c ? c->setConfig(json) : ESP_ERR_INVALID_STATE;
}

const char* Runtime::failReason(const CapabilityDef& def) const
{
    const Capability* c = resolve(def);
    return c ? c->failReason() : "";
}

const char* Runtime::activeTransport() const
{
    // Always the transport compiled into this image (IotTransport), not NVS wish.
    return tx_.active();
}

OpResult Runtime::create(std::string_view name, bool fromRpc)
{
    if (!isValidName(name)) {
        return {400, "invalid name", {}};
    }
    if (find(name)) {
        return fromRpc ? OpResult{400, "builtin always present", {}}
                       : OpResult{409, "already exists", {}};
    }
    return {404, "unknown applet", {}};
}

OpResult Runtime::destroy(std::string_view name)
{
    if (!find(name)) {
        return {404, "not installed", {}};
    }
    // Every installed capability is builtin and always present in the image.
    return {400, "builtin always present", {}};
}

OpResult Runtime::start(std::string_view name)
{
    const CapabilityDef* d = find(name);
    if (!d) {
        return {404, "not installed", {}};
    }
    if (infoOf(*d).state == State::Running) {
        return {0, "ok", {}};
    }
    if (d->role == Role::Transport) {
        // Transport start only via transport.set / bootstrap.
        if (std::string_view(activeTransport()) == name) {
            const esp_err_t err = startCapability(*d);
            if (err != ESP_OK) {
                const char* why = failReason(*d);
                return {409, why[0] ? why : "out of memory", {}};
            }
            // Transport not in Normal autostart list — do not persist here
            // (would wipe NVS before loadAutostart during bootstrap).
            notifyChanged();
            return {0, "ok", {}};
        }
        return {409, "use transport.set", {}};
    }
    if (d->dependsOn && d->dependsOn[0] && !isRunning(d->dependsOn)) {
        return {409, "dependency not running", {}};
    }
    const esp_err_t err = startCapability(*d);
    if (err == ESP_ERR_NO_MEM) {
        return {409, "out of memory", {}};
    }
    if (err != ESP_OK) {
        const char* why = failReason(*d);
        return {409, why[0] ? why : esp_err_to_name(err), {}};
    }
    // Core always-on: persist only Normal start/stop, else bootstrap start(iot)
    // writes empty autostart before loadAutostart runs.
    if (d->role == Role::Normal) {
        persistAutostart();
    }
    notifyChanged();
    return {0, "ok", {}};
}

OpResult Runtime::stop(std::string_view name)
{
    const CapabilityDef* d = find(name);
    if (!d) {
        return {404, "not installed", {}};
    }
    const State st = infoOf(*d).state;
    if (d->role == Role::Transport && st == State::Running) {
        return {409, "use transport.set", {}};
    }
    if (d->role == Role::Core && st == State::Running) {
        return {409, "always on", {}};
    }
    if (refsOf(*d) > 0) {
        return {409, "refs > 0", {}};
    }
    if (st != State::Running && st != State::Failed) {
        return {0, "ok", {}};
    }
    const esp_err_t err = stopCapability(*d);
    if (err != ESP_OK) {
        return {500, esp_err_to_name(err), {}};
    }
    persistAutostart();
    notifyChanged();
    return {0, "ok", {}};
}

OpResult Runtime::setTransport(std::string_view transport)
{
    return tx_.set(transport, find(transport) != nullptr);
}

void Runtime::persistAutostart() const
{
    embed::NvsStore nvs;
    if (nvs.open(kNvsNs) != ESP_OK) {
        return;
    }
    // Persist Normal capabilities only — Core always starts; Transport via transport NVS.
    std::string list;
    for (size_t i = 0; i < registry_.size(); ++i) {
        const auto* d = registry_.at(i);
        if (!d || d->role != Role::Normal) {
            continue;
        }
        if (infoOf(*d).state == State::Running) {
            if (!list.empty()) {
                list += ',';
            }
            list += d->name;
        }
    }
    esp_err_t err = nvs.setString(kNvsAutostart, list.c_str());
    if (err == ESP_OK) {
        err = nvs.commit();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "persist autostart failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGD(TAG, "autostart save %s", list.empty() ? "-" : list.c_str());
    }
    nvs.close();
}

void Runtime::startNormals(const bool* wantBySlot)
{
    for (size_t pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < registry_.size(); ++i) {
            if (wantBySlot && !wantBySlot[i]) {
                continue;
            }
            const CapabilityDef* d = registry_.at(i);
            if (!d || d->role != Role::Normal) {
                continue;
            }
            const bool hasDep = d->dependsOn && d->dependsOn[0];
            if (pass == 0 && hasDep) {
                continue;
            }
            if (pass == 1 && !hasDep) {
                continue;
            }
            (void)start(d->name);
        }
    }
}

bool Runtime::loadAutostart()
{
    embed::NvsStore nvs;
    char buf[256]{};
    if (nvs.open(kNvsNs, NVS_READONLY) != ESP_OK) {
        return false;
    }
    if (!nvs.getString(kNvsAutostart, buf, sizeof(buf))) {
        nvs.close();
        return false;
    }
    nvs.close();

    bool want[CapabilityRegistry::kMax]{};
    char* save = nullptr;
    for (char* tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(nullptr, ",", &save)) {
        if (!isValidName(tok)) {
            continue;
        }
        for (size_t i = 0; i < registry_.size(); ++i) {
            const CapabilityDef* d = registry_.at(i);
            if (d && std::strcmp(d->name, tok) == 0) {
                want[i] = true;
                break;
            }
        }
    }
    ESP_LOGD(TAG, "autostart load %s", buf[0] ? buf : "-");
    startNormals(want);
    return true;
}

void Runtime::startActiveTransport()
{
    for (size_t i = 0; i < registry_.size(); ++i) {
        const CapabilityDef* d = registry_.at(i);
        if (!d || d->role != Role::Transport) {
            continue;
        }
        if (std::strcmp(d->name, tx_.active()) == 0) {
            (void)startCapability(*d);
        } else if (infoOf(*d).state == State::Running) {
            (void)stopCapability(*d);
        }
    }
}

void Runtime::bootstrap(const char* compiledTransport)
{
    // Initial active transport = what main already started as IotTransport.
    tx_.bindCompiled(compiledTransport);
    startActiveTransport();

    // Core (iot) always on.
    for (size_t i = 0; i < registry_.size(); ++i) {
        const CapabilityDef* d = registry_.at(i);
        if (d && d->role == Role::Core) {
            (void)start(d->name);
        }
    }

    if (!loadAutostart()) {
        // First boot: enable all Normal capabilities, then remember the set.
        ESP_LOGI(TAG, "autostart miss -> start all");
        startNormals(nullptr);
        persistAutostart();
    }
    notifyChanged();
}

void Runtime::forEach(VisitFn fn, void* ctx) const
{
    if (!fn) {
        return;
    }
    for (size_t i = 0; i < registry_.size(); ++i) {
        const CapabilityDef* d = registry_.at(i);
        if (d) {
            fn(*d, infoOf(*d).state, ctx);
        }
    }
}

std::string Runtime::listJson() const
{
    return registry_.listJson(&infoThunk, this);
}

std::string Runtime::statusJson() const
{
    return registry_.statusJson(&infoThunk, this);
}

std::string Runtime::appsReportedJson() const
{
    return registry_.appsJson(&infoThunk, this);
}

std::string Runtime::transportReportedJson() const
{
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "active", tx_.active());
    cJSON* avail = cJSON_AddArrayToObject(o, "available");
    for (size_t i = 0; i < registry_.size(); ++i) {
        const CapabilityDef* d = registry_.at(i);
        if (d && d->role == Role::Transport) {
            cJSON_AddItemToArray(avail, cJSON_CreateString(d->name));
        }
    }
    char* printed = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    std::string out = printed ? printed : "{}";
    free(printed);
    return out;
}

std::string Runtime::featuresReportedJson() const
{
    cJSON* arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, cJSON_CreateString("applets"));
#if EMBED_APPLET_HAS_RPC
    cJSON_AddItemToArray(arr, cJSON_CreateString("rpc"));
#endif
#if EMBED_APPLET_HAS_UART
    cJSON_AddItemToArray(arr, cJSON_CreateString("uart"));
#endif
#if EMBED_APPLET_HAS_LUA
    cJSON_AddItemToArray(arr, cJSON_CreateString("lua"));
#endif
    char* printed = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    std::string out = printed ? printed : "[]";
    free(printed);
    return out;
}

} // namespace embed::applet
