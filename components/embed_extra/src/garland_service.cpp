#include "embed_extra/garland_service.hpp"
#include "embed_extra/garland_effects.hpp"
#include "embed_extra/led_strip_service.hpp"

#include "embed/registry.hpp"
#include "embed_core/nvs_store.hpp"
#include "cJSON.h"
#include "esp_log.h"

#include <cstdio>
#include <cstring>
#include <ctime>

namespace embed {

static constexpr char TAG[] = "app.garland";
static constexpr char kNvsNs[] = "applets";
static constexpr char kNvsKey[] = "garland_cfg";

namespace {

const char* kAutoEffects[] = {
    "blink", "strobe", "breathe", "chase", "comet", "scanner", "fill", "theater",
    "sparkle", "fire", "rainbow", "police", "christmas", nullptr};

bool parseHHMM(const char* s, int& mins)
{
    if (!s || std::strlen(s) < 4) {
        return false;
    }
    int h = 0, m = 0;
    if (std::sscanf(s, "%d:%d", &h, &m) != 2) {
        return false;
    }
    if (h < 0 || h > 23 || m < 0 || m > 59) {
        return false;
    }
    mins = h * 60 + m;
    return true;
}

void formatHHMM(int mins, char* out, size_t cap)
{
    if (mins < 0) {
        mins = 0;
    }
    mins %= 24 * 60;
    std::snprintf(out, cap, "%02d:%02d", mins / 60, mins % 60);
}

bool inWindow(int now, int from, int to)
{
    if (from == to) {
        return true;
    }
    if (from < to) {
        return now >= from && now < to;
    }
    return now >= from || now < to;
}

void copyStr(char* dst, size_t cap, const char* src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    std::snprintf(dst, cap, "%s", src);
}

} // namespace

size_t GarlandService::ramBytes() const
{
    return state_ == applet::State::Running ? 4096 : 0;
}

void GarlandService::loadDefaults()
{
    cfg_ = Config{};
    cfg_.stripCount = 2;
    cfg_.strips[0] = {16, 8};
    cfg_.strips[1] = {17, 8};
    copyStr(cfg_.mode, sizeof(cfg_.mode), "effect");
    copyStr(cfg_.effect, sizeof(cfg_.effect), "off");
    cfg_.intervalMs = 200;
    cfg_.autoMs = 8000;
    cfg_.brightness = 32;
    cfg_.quiet = {false, "23:00", "07:00", "off"};
    cfg_.active = {false, "18:00", "23:00", ""};
}

void GarlandService::loadConfig()
{
    loadDefaults();
    embed::NvsStore nvs;
    char buf[1536]{};
    if (nvs.open(kNvsNs, NVS_READONLY) != ESP_OK) {
        return;
    }
    if (!nvs.getString(kNvsKey, buf, sizeof(buf)) || !buf[0]) {
        nvs.close();
        return;
    }
    nvs.close();
    (void)setConfig(buf);
}

esp_err_t GarlandService::saveConfig() const
{
    const std::string json = configJson();
    embed::NvsStore nvs;
    esp_err_t err = nvs.open(kNvsNs, NVS_READWRITE);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs.setString(kNvsKey, json.c_str());
    if (err == ESP_OK) {
        err = nvs.commit();
    }
    nvs.close();
    return err;
}

void GarlandService::applyTz() const
{
    if (cfg_.tz[0]) {
        setenv("TZ", cfg_.tz, 1);
        tzset();
    }
}

void GarlandService::attachStrips()
{
    auto* strip = ServiceRegistry::instance().getService<LedStripService>();
    if (!strip) {
        return;
    }
    for (uint8_t i = 0; i < cfg_.stripCount; ++i) {
        const auto& s = cfg_.strips[i];
        if (s.length < 1) {
            continue;
        }
        (void)strip->attach(s.gpio, static_cast<uint16_t>(s.length),
                            static_cast<uint8_t>(cfg_.brightness));
    }
}

void GarlandService::paint(bool /*skipDupStatic*/)
{
    auto* strip = ServiceRegistry::instance().getService<LedStripService>();
    if (!strip) {
        return;
    }

    applyTz();
    std::time_t nowSec = std::time(nullptr);
    std::tm local{};
    localtime_r(&nowSec, &local);
    const int mins = local.tm_hour * 60 + local.tm_min;

    bool scheduled = false;
    const char* effect = cfg_.effect;
    if (cfg_.active.enabled) {
        int from = 0, to = 0;
        if (parseHHMM(cfg_.active.from, from) && parseHHMM(cfg_.active.to, to) &&
            !inWindow(mins, from, to)) {
            effect = "off";
            scheduled = true;
        }
    }
    if (!scheduled && cfg_.quiet.enabled) {
        int from = 0, to = 0;
        if (parseHHMM(cfg_.quiet.from, from) && parseHHMM(cfg_.quiet.to, to) &&
            inWindow(mins, from, to)) {
            effect = cfg_.quiet.effect[0] ? cfg_.quiet.effect : "off";
            scheduled = true;
        }
    }
    if (!scheduled && std::strcmp(cfg_.mode, "auto") == 0) {
        int cycle = cfg_.autoMs / (cfg_.intervalMs > 0 ? cfg_.intervalMs : 200);
        if (cycle < 1) {
            cycle = 1;
        }
        int count = 0;
        while (kAutoEffects[count]) {
            ++count;
        }
        if (count > 0) {
            effect = kAutoEffects[(frame_ / cycle) % count];
        }
    }
    effect = garland::normalizeEffect(effect);

    garland::Strip strips[kMaxStrips];
    for (uint8_t i = 0; i < cfg_.stripCount; ++i) {
        strips[i] = {cfg_.strips[i].gpio, cfg_.strips[i].length};
    }
    garland::Cmd cmds[64];
    const int n =
        garland::paintFrame(strips, cfg_.stripCount, effect, frame_, cmds, 64);
    ++frame_;

    for (int i = 0; i < n; ++i) {
        const auto& c = cmds[i];
        if (!strip->attached(c.gpio)) {
            continue;
        }
        uint8_t r = c.on ? c.r : 0;
        uint8_t g = c.on ? c.g : 0;
        uint8_t b = c.on ? c.b : 0;
        (void)strip->setRange(c.gpio, static_cast<uint16_t>(c.offset),
                              static_cast<uint16_t>(c.length), r, g, b);
    }
}

void GarlandService::reschedule()
{
    if (!timer_) {
        return;
    }
    esp_timer_stop(timer_);
    int ms = cfg_.intervalMs;
    if (ms < 80) {
        ms = 80;
    }
    if (ms > 5000) {
        ms = 5000;
    }
    const char* effect = cfg_.effect;
    if (!garland::effectNeedsTick(effect) && std::strcmp(cfg_.mode, "auto") != 0 &&
        !cfg_.quiet.enabled && !cfg_.active.enabled) {
        // Static: still wake occasionally for schedule.
        ms = 15000;
    }
    esp_timer_start_periodic(timer_, static_cast<uint64_t>(ms) * 1000ull);
}

void GarlandService::onTick(void* arg)
{
    auto* self = static_cast<GarlandService*>(arg);
    if (self->state_ != applet::State::Running) {
        return;
    }
    self->paint(true);
}

esp_err_t GarlandService::enable()
{
    if (state_ == applet::State::Running) {
        return ESP_OK;
    }
    loadConfig();
    applyTz();
    attachStrips();
    paint(false);

    if (!timer_) {
        const esp_timer_create_args_t args = {
            .callback = &GarlandService::onTick,
            .arg = this,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "garland",
            .skip_unhandled_events = true,
        };
        if (esp_timer_create(&args, &timer_) != ESP_OK) {
            std::snprintf(fail_, sizeof(fail_), "timer create failed");
            return ESP_FAIL;
        }
    }
    reschedule();
    state_ = applet::State::Running;
    ESP_LOGD(TAG, "start effect=%s n=%u", cfg_.effect, cfg_.stripCount);
    return ESP_OK;
}

void GarlandService::disable()
{
    if (timer_) {
        esp_timer_stop(timer_);
    }
    // Leave strips attached under led capability ownership; clear pixels.
    if (auto* strip = ServiceRegistry::instance().getService<LedStripService>()) {
        for (uint8_t i = 0; i < cfg_.stripCount; ++i) {
            if (strip->attached(cfg_.strips[i].gpio)) {
                (void)strip->clear(cfg_.strips[i].gpio);
            }
        }
    }
    state_ = applet::State::Stopped;
    ESP_LOGD(TAG, "stop");
}

const char* GarlandService::manifestJson()
{
    // Nested object/array schema aligned with platform plugin led-garland form.
    return R"json({"kind":"builtin","title":"LED garland","abi":2,
"description":"WS2812 effects on-device (depends on led)",
"dependsOn":"led",
"properties":[
{"key":"strips","type":"array","label":"Strips","max":4,
 "add":{"gpio":16,"length":8},"add_label":"Add strip","remove_label":"Delete strip",
 "fields":[
  {"key":"gpio","type":"number","label":"GPIO","min":0},
  {"key":"length","type":"number","label":"LEDs","min":1,"max":256}
 ]},
{"key":"mode","type":"enum","label":"Mode","values":["effect","auto"],"default":"effect"},
{"key":"effect","type":"enum","label":"Effect","default":"off",
 "values":["off","white","warm","red","green","blue","blink","strobe","breathe",
  "chase","comet","scanner","fill","theater","sparkle","fire","rainbow","police","christmas"]},
{"key":"interval_ms","type":"number","label":"Frame interval ms","min":80,"max":5000,"default":200},
{"key":"auto_ms","type":"number","label":"Auto cycle ms","min":1000,"max":3600000,"default":8000},
{"key":"brightness","type":"number","label":"Brightness","min":1,"max":255,"default":32},
{"key":"tz","type":"timezone","label":"Timezone","placeholder":"e.g. Europe/Moscow (empty = local)"},
{"key":"quiet","type":"object","label":"Quiet hours (wraps midnight)",
 "fields":[
  {"key":"enabled","type":"boolean","label":"Enabled","default":false},
  {"key":"from","type":"time","label":"From","default":"23:00"},
  {"key":"to","type":"time","label":"To","default":"07:00"},
  {"key":"effect","type":"enum","label":"Effect","default":"off",
   "values":["off","warm","white","breathe"]}
 ]},
{"key":"active","type":"object","label":"Only between (night light)",
 "fields":[
  {"key":"enabled","type":"boolean","label":"Enabled","default":false},
  {"key":"from","type":"time","label":"From","default":"18:00"},
  {"key":"to","type":"time","label":"To","default":"23:00"}
 ]}
]})json";
}

std::string GarlandService::configJson() const
{
    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "strips");
    for (uint8_t i = 0; i < cfg_.stripCount; ++i) {
        cJSON* s = cJSON_CreateObject();
        cJSON_AddNumberToObject(s, "gpio", cfg_.strips[i].gpio);
        cJSON_AddNumberToObject(s, "length", cfg_.strips[i].length);
        cJSON_AddItemToArray(arr, s);
    }
    cJSON_AddStringToObject(root, "mode", cfg_.mode);
    cJSON_AddStringToObject(root, "effect", cfg_.effect);
    cJSON_AddNumberToObject(root, "interval_ms", cfg_.intervalMs);
    cJSON_AddNumberToObject(root, "auto_ms", cfg_.autoMs);
    cJSON_AddNumberToObject(root, "brightness", cfg_.brightness);
    cJSON_AddStringToObject(root, "tz", cfg_.tz);

    auto addWin = [&](const char* key, const Window& w) {
        cJSON* o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "enabled", w.enabled);
        cJSON_AddStringToObject(o, "from", w.from);
        cJSON_AddStringToObject(o, "to", w.to);
        if (w.effect[0]) {
            cJSON_AddStringToObject(o, "effect", w.effect);
        }
        cJSON_AddItemToObject(root, key, o);
    };
    addWin("quiet", cfg_.quiet);
    addWin("active", cfg_.active);

    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = printed ? printed : "{}";
    free(printed);
    return out;
}

esp_err_t GarlandService::setConfig(std::string_view json)
{
    if (json.empty()) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON* root = cJSON_ParseWithLength(json.data(), json.size());
    if (!root || !cJSON_IsObject(root)) {
        if (root) {
            cJSON_Delete(root);
        }
        return ESP_ERR_INVALID_ARG;
    }

    Config next = cfg_;
    if (const cJSON* strips = cJSON_GetObjectItem(root, "strips"); cJSON_IsArray(strips)) {
        next.stripCount = 0;
        const cJSON* it = nullptr;
        cJSON_ArrayForEach(it, strips)
        {
            if (next.stripCount >= kMaxStrips || !cJSON_IsObject(it)) {
                continue;
            }
            const cJSON* gpio = cJSON_GetObjectItem(it, "gpio");
            const cJSON* length = cJSON_GetObjectItem(it, "length");
            if (!cJSON_IsNumber(gpio) || !cJSON_IsNumber(length)) {
                continue;
            }
            int len = length->valueint;
            if (len < 1) {
                len = 1;
            }
            if (len > 256) {
                len = 256;
            }
            next.strips[next.stripCount++] = {gpio->valueint, len};
        }
    }
    if (const cJSON* mode = cJSON_GetObjectItem(root, "mode");
        cJSON_IsString(mode) && mode->valuestring) {
        copyStr(next.mode, sizeof(next.mode),
                std::strcmp(mode->valuestring, "auto") == 0 ? "auto" : "effect");
    }
    if (const cJSON* effect = cJSON_GetObjectItem(root, "effect");
        cJSON_IsString(effect) && effect->valuestring) {
        copyStr(next.effect, sizeof(next.effect), garland::normalizeEffect(effect->valuestring));
    }
    if (const cJSON* iv = cJSON_GetObjectItem(root, "interval_ms"); cJSON_IsNumber(iv)) {
        int v = iv->valueint;
        if (v < 80) {
            v = 80;
        }
        if (v > 5000) {
            v = 5000;
        }
        next.intervalMs = v;
    }
    if (const cJSON* am = cJSON_GetObjectItem(root, "auto_ms"); cJSON_IsNumber(am)) {
        int v = am->valueint;
        if (v < 1000) {
            v = 8000;
        }
        next.autoMs = v;
    }
    if (const cJSON* br = cJSON_GetObjectItem(root, "brightness"); cJSON_IsNumber(br)) {
        int v = br->valueint;
        if (v < 1) {
            v = 32;
        }
        if (v > 255) {
            v = 255;
        }
        next.brightness = v;
    }
    if (const cJSON* tz = cJSON_GetObjectItem(root, "tz"); cJSON_IsString(tz) && tz->valuestring) {
        copyStr(next.tz, sizeof(next.tz), tz->valuestring);
    }

    auto parseWin = [](const cJSON* o, Window& w, const char* defEffect) {
        if (!cJSON_IsObject(o)) {
            return;
        }
        if (const cJSON* en = cJSON_GetObjectItem(o, "enabled"); cJSON_IsBool(en)) {
            w.enabled = cJSON_IsTrue(en);
        }
        if (const cJSON* from = cJSON_GetObjectItem(o, "from");
            cJSON_IsString(from) && from->valuestring) {
            int mins = 0;
            if (parseHHMM(from->valuestring, mins)) {
                formatHHMM(mins, w.from, sizeof(w.from));
            } else {
                w.enabled = false;
            }
        }
        if (const cJSON* to = cJSON_GetObjectItem(o, "to"); cJSON_IsString(to) && to->valuestring) {
            int mins = 0;
            if (parseHHMM(to->valuestring, mins)) {
                formatHHMM(mins, w.to, sizeof(w.to));
            } else {
                w.enabled = false;
            }
        }
        if (const cJSON* ef = cJSON_GetObjectItem(o, "effect");
            cJSON_IsString(ef) && ef->valuestring) {
            copyStr(w.effect, sizeof(w.effect), garland::normalizeEffect(ef->valuestring));
        } else if (defEffect && !w.effect[0]) {
            copyStr(w.effect, sizeof(w.effect), defEffect);
        }
    };
    parseWin(cJSON_GetObjectItem(root, "quiet"), next.quiet, "off");
    parseWin(cJSON_GetObjectItem(root, "active"), next.active, "");

    cJSON_Delete(root);
    cfg_ = next;
    frame_ = 0;
    const esp_err_t err = saveConfig();
    if (err != ESP_OK) {
        return err;
    }
    if (state_ == applet::State::Running) {
        applyTz();
        attachStrips();
        paint(false);
        reschedule();
    }
    return ESP_OK;
}

} // namespace embed
