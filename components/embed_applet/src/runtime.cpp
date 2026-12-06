#include "embed_applet/runtime.hpp"
#include "embed_applet/modules.hpp"

#include "embed_core/device_settings.hpp"
#include "embed_core/nvs_store.hpp"

#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <cstdio>
#include <cstring>

namespace embed::applet {

static constexpr char TAG[] = "AppletRuntime";
static constexpr char kNvsNs[] = "applets";
static constexpr char kNvsAutostart[] = "autostart"; // comma-separated names
static constexpr char kNvsTransport[] = "transport";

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

void Runtime::setTransportSwitchHook(TransportSwitchFn fn, void* ctx)
{
    switchFn_ = fn;
    switchCtx_ = ctx;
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

bool Runtime::registerFactory(std::unique_ptr<Factory> factory)
{
    if (!factory || factoryCount_ >= kMaxFactories) {
        return false;
    }
    if (findFactory(factory->name())) {
        ESP_LOGW(TAG, "factory '%s' already registered", factory->name());
        return false;
    }
    factories_[factoryCount_++] = std::move(factory);
    return true;
}

bool Runtime::adopt(std::unique_ptr<Applet> applet)
{
    if (!applet || slotCount_ >= kMaxInstances) {
        return false;
    }
    if (find(applet->name())) {
        return false;
    }
    slots_[slotCount_++].applet = std::move(applet);
    return true;
}

void Runtime::forEach(void (*fn)(Applet& applet, void* ctx), void* ctx)
{
    if (!fn) {
        return;
    }
    for (size_t i = 0; i < slotCount_; ++i) {
        if (slots_[i].applet) {
            fn(*slots_[i].applet, ctx);
        }
    }
}

Factory* Runtime::findFactory(std::string_view name)
{
    for (size_t i = 0; i < factoryCount_; ++i) {
        if (factories_[i] && name == factories_[i]->name()) {
            return factories_[i].get();
        }
    }
    return nullptr;
}

const Factory* Runtime::findFactory(std::string_view name) const
{
    for (size_t i = 0; i < factoryCount_; ++i) {
        if (factories_[i] && name == factories_[i]->name()) {
            return factories_[i].get();
        }
    }
    return nullptr;
}

int Runtime::findSlotIndex(std::string_view name) const
{
    for (size_t i = 0; i < slotCount_; ++i) {
        if (slots_[i].applet && name == slots_[i].applet->name()) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

Applet* Runtime::find(std::string_view name)
{
    const int i = findSlotIndex(name);
    return i >= 0 ? slots_[static_cast<size_t>(i)].applet.get() : nullptr;
}

const Applet* Runtime::find(std::string_view name) const
{
    const int i = findSlotIndex(name);
    return i >= 0 ? slots_[static_cast<size_t>(i)].applet.get() : nullptr;
}

const char* Runtime::activeTransport() const
{
    // Always the transport compiled into this image (IotTransport), not NVS wish.
    return compiledTransport_;
}

OpResult Runtime::create(std::string_view name, bool fromRpc)
{
    if (!isValidName(name)) {
        return {400, "invalid name", {}};
    }
    Factory* f = findFactory(name);
    if (!f) {
        return {404, "unknown applet", {}};
    }
    if (fromRpc && f->kind() == Kind::Builtin) {
        return {400, "builtin always present", {}};
    }
    if (find(name)) {
        return {409, "already exists", {}};
    }
    if (slotCount_ >= kMaxInstances) {
        return {409, "out of memory", {}};
    }
    auto applet = f->create();
    if (!applet) {
        return {409, "out of memory", {}};
    }
    slots_[slotCount_++].applet = std::move(applet);
    notifyChanged();
    return {0, "ok", {}};
}

OpResult Runtime::erase(std::string_view name)
{
    const int idx = findSlotIndex(name);
    if (idx < 0) {
        return {404, "not installed", {}};
    }
    Applet* a = slots_[static_cast<size_t>(idx)].applet.get();
    if (a->state() == State::Running) {
        return {409, "stop applet before remove", {}};
    }
    slots_[static_cast<size_t>(idx)].applet.reset();
    for (size_t i = static_cast<size_t>(idx); i + 1 < slotCount_; ++i) {
        slots_[i] = std::move(slots_[i + 1]);
    }
    --slotCount_;
    slots_[slotCount_].applet.reset();
    persistAutostart();
    notifyChanged();
    return {0, "ok", {}};
}

OpResult Runtime::destroy(std::string_view name)
{
    const int idx = findSlotIndex(name);
    if (idx < 0) {
        return {404, "not installed", {}};
    }
    Applet* a = slots_[static_cast<size_t>(idx)].applet.get();
    if (a->kind() == Kind::Builtin) {
        return {400, "builtin always present", {}};
    }
    if (a->role() == Role::Transport && a->state() == State::Running) {
        return {409, "transport applet", {}};
    }
    if (a->role() == Role::Core) {
        return {409, "always on", {}};
    }
    if (a->state() == State::Running) {
        return {409, "disable applet before destroy", {}};
    }
    return erase(name);
}

OpResult Runtime::start(std::string_view name)
{
    Applet* a = find(name);
    if (!a) {
        return {404, "not installed", {}};
    }
    if (a->state() == State::Running) {
        return {0, "ok", {}};
    }
    if (a->role() == Role::Transport) {
        // Transport start only via transport.set / bootstrap.
        if (std::string_view(activeTransport()) == name) {
            const esp_err_t err = a->start();
            if (err != ESP_OK) {
                return {409, a->failReason()[0] ? a->failReason() : "out of memory", {}};
            }
            // Transport not in Normal autostart list — do not persist here
            // (would wipe NVS before loadAutostart during bootstrap).
            notifyChanged();
            return {0, "ok", {}};
        }
        return {409, "use transport.set", {}};
    }
    Applet* dep = nullptr;
    if (const char* depName = a->dependsOn(); depName && depName[0]) {
        dep = find(depName);
        if (!dep || dep->state() != State::Running) {
            return {409, "dependency not running", {}};
        }
    }
    const esp_err_t err = a->start();
    if (err == ESP_ERR_NO_MEM) {
        return {409, "out of memory", {}};
    }
    if (err != ESP_OK) {
        return {409, a->failReason()[0] ? a->failReason() : esp_err_to_name(err), {}};
    }
    if (dep) {
        dep->addRef();
    }
    // Core always-on: persist only Normal start/stop, else bootstrap start(iot)
    // writes empty autostart before loadAutostart runs.
    if (a->role() == Role::Normal) {
        persistAutostart();
    }
    notifyChanged();
    return {0, "ok", {}};
}

OpResult Runtime::stop(std::string_view name)
{
    Applet* a = find(name);
    if (!a) {
        return {404, "not installed", {}};
    }
    if (a->role() == Role::Transport && a->state() == State::Running) {
        return {409, "use transport.set", {}};
    }
    if (a->role() == Role::Core && a->state() == State::Running) {
        return {409, "always on", {}};
    }
    if (a->refs() > 0) {
        return {409, "refs > 0", {}};
    }
    if (a->state() != State::Running && a->state() != State::Failed) {
        return {0, "ok", {}};
    }
    const char* depName = a->dependsOn();
    const esp_err_t err = a->stop();
    if (err != ESP_OK) {
        return {500, esp_err_to_name(err), {}};
    }
    if (depName && depName[0]) {
        if (Applet* dep = find(depName)) {
            dep->releaseRef();
        }
    }
    persistAutostart();
    notifyChanged();
    return {0, "ok", {}};
}

void Runtime::setActiveTransportName(const char* name)
{
    if (!name || !name[0]) {
        return;
    }
    std::snprintf(compiledTransport_, sizeof(compiledTransport_), "%s", name);
}

OpResult Runtime::setTransport(std::string_view transport)
{
    if (transport != "mqtt" && transport != "coap") {
        return {400, "invalid name", {}};
    }
#if !EMBED_APPLET_HAS_MQTT
    if (transport == "mqtt") {
        return {404, "mqtt not built", {}};
    }
#endif
#if !EMBED_APPLET_HAS_COAP
    if (transport == "coap") {
        return {404, "coap not built", {}};
    }
#endif
    if (transport == activeTransport() && !transportPending_) {
        return {0, "ok", {}};
    }
    if (transportPending_) {
        return {503, "applet runtime busy", {}};
    }
    if (transport == "coap") {
        // Soft pre-check: detailed PSK check happens in IotService::switchTransport.
    }
    if (!find(transport) && findFactory(transport)) {
        (void)create(transport);
    }
    if (!find(transport)) {
        return {404, "unknown builtin", {}};
    }

    embed::NvsStore nvs;
    if (nvs.open(kNvsNs) == ESP_OK) {
        nvs.setString(kNvsTransport, std::string(transport).c_str());
        nvs.commit();
        nvs.close();
    }
    std::snprintf(pendingTransport_, sizeof(pendingTransport_), "%.*s",
                  static_cast<int>(transport.size()), transport.data());
    transportPending_ = true;
    xTaskCreate(transportSwitchTask, "applet_tx", 6144, this, 5, nullptr);
    return {0, "scheduled", {}};
}

void Runtime::transportSwitchTask(void* arg)
{
    auto* self = static_cast<Runtime*>(arg);
    // Let the RPC reply leave on the current session first.
    vTaskDelay(pdMS_TO_TICKS(400));
    const char* want = self->pendingTransport_;
    ESP_LOGW(TAG, "transport.set → %s (reboot)", want);
    self->transportPending_ = false;
    // Full reboot: tear down MQTT/CoAP/libcoap completely; bootstrap reads NVS.
    embed::scheduleReboot(200);
    vTaskDelete(nullptr);
}

void Runtime::persistAutostart() const
{
    embed::NvsStore nvs;
    if (nvs.open(kNvsNs) != ESP_OK) {
        return;
    }
    // Persist Normal applets only — Core always starts; Transport via transport NVS.
    std::string list;
    for (size_t i = 0; i < slotCount_; ++i) {
        auto* a = slots_[i].applet.get();
        if (!a || a->role() != Role::Normal) {
            continue;
        }
        if (a->state() == State::Running) {
            if (!list.empty()) {
                list += ',';
            }
            list += a->name();
        }
    }
    esp_err_t err = nvs.setString(kNvsAutostart, list.c_str());
    if (err == ESP_OK) {
        err = nvs.commit();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "persist autostart failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "autostart=%s", list.empty() ? "(none)" : list.c_str());
    }
    nvs.close();
}

void Runtime::startNormals(const bool* wantBySlot)
{
    for (size_t pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < slotCount_; ++i) {
            if (wantBySlot && !wantBySlot[i]) {
                continue;
            }
            Applet* a = slots_[i].applet.get();
            if (!a || a->role() != Role::Normal) {
                continue;
            }
            const bool hasDep = a->dependsOn() && a->dependsOn()[0];
            if (pass == 0 && hasDep) {
                continue;
            }
            if (pass == 1 && !hasDep) {
                continue;
            }
            (void)start(a->name());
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

    bool want[kMaxInstances]{};
    char* save = nullptr;
    for (char* tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(nullptr, ",", &save)) {
        if (!isValidName(tok)) {
            continue;
        }
        if (!find(tok) && findFactory(tok)) {
            (void)create(tok);
        }
        const int idx = findSlotIndex(tok);
        if (idx >= 0) {
            want[static_cast<size_t>(idx)] = true;
        }
    }
    ESP_LOGI(TAG, "autostart load: %s", buf[0] ? buf : "(empty)");
    startNormals(want);
    return true;
}

void Runtime::bootstrap(const char* compiledTransport)
{
    // Initial active transport = what main already started as IotTransport.
    if (compiledTransport && compiledTransport[0]) {
        std::snprintf(compiledTransport_, sizeof(compiledTransport_), "%s", compiledTransport);
    }

    // Persist active name; both mqtt and coap applets exist for transport.set.
    embed::NvsStore nvs;
    if (nvs.open(kNvsNs) == ESP_OK) {
        nvs.setString(kNvsTransport, compiledTransport_);
        nvs.commit();
        nvs.close();
    }

    for (size_t i = 0; i < factoryCount_; ++i) {
        auto* f = factories_[i].get();
        if (!f || f->role() != Role::Transport) {
            continue;
        }
        if (!find(f->name())) {
            (void)create(f->name());
        }
        Applet* tx = find(f->name());
        if (!tx) {
            continue;
        }
        if (std::strcmp(f->name(), compiledTransport_) == 0) {
            (void)tx->start();
        } else if (tx->state() == State::Running) {
            (void)tx->stop();
        }
    }

    // Instances always exist; lifecycle for Normal comes from NVS autostart.
    for (size_t i = 0; i < factoryCount_; ++i) {
        auto* f = factories_[i].get();
        if (!f || f->role() == Role::Transport) {
            continue;
        }
        if (!find(f->name())) {
            (void)create(f->name());
        }
    }

    // Core (iot) always on.
    for (size_t i = 0; i < slotCount_; ++i) {
        Applet* a = slots_[i].applet.get();
        if (a && a->role() == Role::Core) {
            (void)start(a->name());
        }
    }

    if (!loadAutostart()) {
        // First boot: enable all Normal applets, then remember the set.
        ESP_LOGI(TAG, "no autostart key — default start all Normal");
        startNormals(nullptr);
        persistAutostart();
    }
    notifyChanged();
}

std::string Runtime::listJson() const
{
    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "applets");

    for (size_t i = 0; i < slotCount_; ++i) {
        auto* a = slots_[i].applet.get();
        if (!a) {
            continue;
        }
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", a->name());
        cJSON_AddStringToObject(item, "kind", kindName(a->kind()));
        cJSON_AddStringToObject(item, "role", roleName(a->role()));
        cJSON_AddStringToObject(item, "state", stateName(a->state()));
        cJSON_AddNumberToObject(item, "ram", static_cast<double>(a->ramBytes()));
        cJSON_AddNumberToObject(item, "refs", a->refs());
        cJSON_AddStringToObject(item, "version", a->version());
        if (const char* dep = a->dependsOn(); dep && dep[0]) {
            cJSON_AddStringToObject(item, "dependsOn", dep);
        }
        if (const char* const* soft = a->softDepends(); soft) {
            cJSON* softArr = cJSON_AddArrayToObject(item, "softDepends");
            for (const char* const* p = soft; *p; ++p) {
                cJSON_AddItemToArray(softArr, cJSON_CreateString(*p));
            }
        }
        cJSON_AddItemToArray(arr, item);
    }

    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = printed ? printed : "{}";
    free(printed);
    return out;
}

std::string Runtime::statusJson() const
{
    cJSON* root = cJSON_CreateObject();
    cJSON* apps = cJSON_AddObjectToObject(root, "apps");
    for (size_t i = 0; i < slotCount_; ++i) {
        auto* a = slots_[i].applet.get();
        if (!a) {
            continue;
        }
        cJSON_AddStringToObject(apps, a->name(), stateName(a->state()));
    }
    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = printed ? printed : "{}";
    free(printed);
    return out;
}

std::string Runtime::appsReportedJson() const
{
    cJSON* apps = cJSON_CreateObject();
    for (size_t i = 0; i < slotCount_; ++i) {
        auto* a = slots_[i].applet.get();
        if (!a) {
            continue;
        }
        cJSON_AddStringToObject(apps, a->name(), stateName(a->state()));
    }
    char* printed = cJSON_PrintUnformatted(apps);
    cJSON_Delete(apps);
    std::string out = printed ? printed : "{}";
    free(printed);
    return out;
}

std::string Runtime::transportReportedJson() const
{
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "active", activeTransport());
    cJSON* avail = cJSON_AddArrayToObject(o, "available");
    for (size_t i = 0; i < factoryCount_; ++i) {
        auto* f = factories_[i].get();
        if (f && f->role() == Role::Transport) {
            cJSON_AddItemToArray(avail, cJSON_CreateString(f->name()));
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
