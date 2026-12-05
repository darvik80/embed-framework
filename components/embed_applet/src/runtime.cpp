#include "embed_applet/runtime.hpp"

#include "embed_core/device_settings.hpp"
#include "embed_core/nvs_store.hpp"

#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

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

OpResult Runtime::create(std::string_view name)
{
    if (!isValidName(name)) {
        return {400, "invalid name", {}};
    }
    if (find(name)) {
        return {409, "already exists", {}};
    }
    Factory* f = findFactory(name);
    if (!f) {
        return {404, "unknown builtin", {}};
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
    if (a->kind() != Kind::Builtin) {
        return {400, "destroy only builtin", {}};
    }
    if (a->role() == Role::Transport && a->state() == State::Running) {
        return {409, "transport applet", {}};
    }
    if (a->state() == State::Running) {
        return {409, "stop applet before destroy", {}};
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
            persistAutostart();
            notifyChanged();
            return {0, "ok", {}};
        }
        return {409, "use transport.set", {}};
    }
    const esp_err_t err = a->start();
    if (err == ESP_ERR_NO_MEM) {
        return {409, "out of memory", {}};
    }
    if (err != ESP_OK) {
        return {409, a->failReason()[0] ? a->failReason() : esp_err_to_name(err), {}};
    }
    persistAutostart();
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
    if (a->refs() > 0) {
        return {409, "refs > 0", {}};
    }
    if (a->state() != State::Running && a->state() != State::Failed) {
        return {0, "ok", {}};
    }
    const esp_err_t err = a->stop();
    if (err != ESP_OK) {
        return {500, esp_err_to_name(err), {}};
    }
    persistAutostart();
    notifyChanged();
    return {0, "ok", {}};
}

OpResult Runtime::restart(std::string_view name)
{
    Applet* a = find(name);
    if (!a) {
        return {404, "not installed", {}};
    }
    if (a->role() == Role::Transport) {
        return {409, "use transport.set", {}};
    }
    if (a->state() == State::Running || a->state() == State::Failed) {
        const auto st = stop(name);
        if (st.code != 0) {
            return st;
        }
    }
    return start(name);
}

OpResult Runtime::setTransport(std::string_view transport)
{
    if (transport != "mqtt" && transport != "coap") {
        return {400, "invalid name", {}};
    }
    if (transport == activeTransport() && !transportPending_) {
        return {0, "ok", {}};
    }
    // v1 images link exactly one transport (Kconfig). Switching to the other
    // requires a different firmware build — do not lie via NVS/reported.
    if (transport != std::string_view(compiledTransport_)) {
        return {409, "not linked in firmware", {}};
    }
    return {0, "ok", {}};
}

void Runtime::transportSwitchTask(void* arg)
{
    auto* self = static_cast<Runtime*>(arg);
    vTaskDelay(pdMS_TO_TICKS(400));
    const char* want = self->pendingTransport_;
    ESP_LOGW(TAG, "transport.set → %s (reboot to apply if not linked)", want);
    // Same-image switch only when both transports are factories and the target
    // instance exists. Otherwise reboot with NVS preference.
    Applet* target = self->find(want);
    Applet* current = nullptr;
    for (size_t i = 0; i < self->slotCount_; ++i) {
        auto* a = self->slots_[i].applet.get();
        if (a && a->role() == Role::Transport && a->state() == State::Running) {
            current = a;
            break;
        }
    }
    if (target && current && target != current) {
        (void)current->stop();
        if (target->start() == ESP_OK) {
            self->transportPending_ = false;
            self->notifyChanged();
            vTaskDelete(nullptr);
            return;
        }
    }
    embed::scheduleReboot(200);
    vTaskDelete(nullptr);
}

void Runtime::persistAutostart() const
{
    embed::NvsStore nvs;
    if (nvs.open(kNvsNs) != ESP_OK) {
        return;
    }
    std::string list;
    for (size_t i = 0; i < slotCount_; ++i) {
        auto* a = slots_[i].applet.get();
        if (!a || a->role() == Role::Transport) {
            continue;
        }
        if (a->state() == State::Running) {
            if (!list.empty()) {
                list += ',';
            }
            list += a->name();
        }
    }
    nvs.setString(kNvsAutostart, list.c_str());
    nvs.commit();
    nvs.close();
}

void Runtime::loadAutostart()
{
    embed::NvsStore nvs;
    char buf[256]{};
    if (nvs.open(kNvsNs, NVS_READONLY) != ESP_OK) {
        return;
    }
    if (!nvs.getString(kNvsAutostart, buf, sizeof(buf))) {
        nvs.close();
        return;
    }
    nvs.close();

    char* save = nullptr;
    for (char* tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(nullptr, ",", &save)) {
        if (!isValidName(tok)) {
            continue;
        }
        if (!find(tok) && findFactory(tok)) {
            (void)create(tok);
        }
        (void)start(tok);
    }
}

void Runtime::discoverScripts()
{
    if (!storageMounted_) {
        return;
    }
    DIR* dir = opendir(kAppsDir);
    if (!dir) {
        return;
    }
    while (dirent* ent = readdir(dir)) {
        if (!ent->d_name[0] || ent->d_name[0] == '.') {
            continue;
        }
        if (!isValidName(ent->d_name)) {
            continue;
        }
        if (find(ent->d_name)) {
            continue;
        }
        // Script adoption is filled by embed_script_lua via external hook:
        // look for main.lua; if present, call registered script loader.
        char path[128];
        std::snprintf(path, sizeof(path), "%.64s/%.15s/main.lua", kAppsDir, ent->d_name);
        struct stat st {};
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
            continue;
        }
        ESP_LOGI(TAG, "found script dir %s (loader registers later)", ent->d_name);
    }
    closedir(dir);
}

void Runtime::bootstrap(const char* compiledTransport)
{
    // Ground truth = transport linked into this image (from main / IotTransport).
    if (compiledTransport && compiledTransport[0]) {
        std::snprintf(compiledTransport_, sizeof(compiledTransport_), "%s", compiledTransport);
    }

    // Clear stale NVS preference left by older transport.set (e.g. "mqtt" while
    // firmware is CoAP-only) so reported.transport.active cannot lie.
    embed::NvsStore nvs;
    char pref[8]{};
    if (nvs.open(kNvsNs) == ESP_OK) {
        if (nvs.getString(kNvsTransport, pref, sizeof(pref)) && pref[0] &&
            std::strcmp(pref, compiledTransport_) != 0) {
            ESP_LOGW(TAG, "NVS transport=%s ignored; firmware linked %s", pref,
                     compiledTransport_);
            nvs.setString(kNvsTransport, compiledTransport_);
            nvs.commit();
        }
        nvs.close();
    }

    // Only the linked transport applet is running; the other stays missing/stopped.
    for (size_t i = 0; i < factoryCount_; ++i) {
        auto* f = factories_[i].get();
        if (!f || f->role() != Role::Transport) {
            continue;
        }
        if (std::strcmp(f->name(), compiledTransport_) == 0) {
            if (!find(f->name())) {
                (void)create(f->name());
            }
            if (Applet* tx = find(f->name())) {
                (void)tx->start();
            }
        } else if (Applet* other = find(f->name())) {
            if (other->state() == State::Running) {
                (void)other->stop();
            }
        }
    }

    // Auto-create non-transport builtins that are typically always present.
    for (size_t i = 0; i < factoryCount_; ++i) {
        auto* f = factories_[i].get();
        if (!f || f->role() == Role::Transport) {
            continue;
        }
        if (!find(f->name())) {
            (void)create(f->name());
        }
        (void)start(f->name());
    }

    discoverScripts();
    loadAutostart();
    notifyChanged();
}

std::string Runtime::listJson() const
{
    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "applets");

    // Instances
    for (size_t i = 0; i < slotCount_; ++i) {
        auto* a = slots_[i].applet.get();
        if (!a) {
            continue;
        }
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", a->name());
        cJSON_AddStringToObject(item, "kind", kindName(a->kind()));
        cJSON_AddStringToObject(item, "state", stateName(a->state()));
        cJSON_AddNumberToObject(item, "ram", static_cast<double>(a->ramBytes()));
        cJSON_AddNumberToObject(item, "refs", a->refs());
        cJSON_AddStringToObject(item, "version", a->version());
        cJSON_AddItemToArray(arr, item);
    }

    // Missing factories
    for (size_t i = 0; i < factoryCount_; ++i) {
        auto* f = factories_[i].get();
        if (!f || find(f->name())) {
            continue;
        }
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", f->name());
        cJSON_AddStringToObject(item, "kind", "builtin");
        cJSON_AddStringToObject(item, "state", "missing");
        cJSON_AddNumberToObject(item, "ram", 0);
        cJSON_AddNumberToObject(item, "refs", 0);
        cJSON_AddStringToObject(item, "version", f->version());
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
    for (size_t i = 0; i < factoryCount_; ++i) {
        auto* f = factories_[i].get();
        if (!f || find(f->name())) {
            continue;
        }
        cJSON_AddStringToObject(apps, f->name(), "missing");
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
    cJSON_AddItemToArray(arr, cJSON_CreateString("transport-mqtt"));
    cJSON_AddItemToArray(arr, cJSON_CreateString("transport-coap"));
    char* printed = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    std::string out = printed ? printed : "[]";
    free(printed);
    return out;
}

} // namespace embed::applet
