#include "cogitor_iot/iot_applet.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/iot_features.hpp"

#include "embed/registry.hpp"

#include <cstdio>
#include <string>

namespace cogitor::iot {

namespace {

std::string iotManifest()
{
    // properties[] only for features compiled into the image.
    char props[896];
    size_t len = 0;
    props[len++] = '[';
    props[len] = '\0';

    auto addProp = [&](const char* jsonObj) -> bool {
        const int n = std::snprintf(props + len, sizeof(props) > len ? sizeof(props) - len : 0,
                                    "%s%s", len > 1 ? "," : "", jsonObj);
        if (n < 0 || static_cast<size_t>(n) >= (sizeof(props) > len ? sizeof(props) - len : 0)) {
            return false;
        }
        len += static_cast<size_t>(n);
        return true;
    };

#if COGITOR_IOT_HAS_NTP
    if (!addProp("{\"key\":\"ntpEnabled\",\"type\":\"boolean\",\"label\":\"Sync NTP\",\"default\":true}")) {
        return "{}";
    }
#endif
#if COGITOR_IOT_HAS_LOGS
    if (!addProp("{\"key\":\"logsEnabled\",\"type\":\"boolean\",\"label\":\"Upload logs\",\"default\":true}") ||
        !addProp("{\"key\":\"logLevel\",\"type\":\"enum\",\"label\":\"Log level\","
                 "\"values\":[\"error\",\"warn\",\"info\",\"debug\",\"verbose\"],\"default\":\"info\"}")) {
        return "{}";
    }
#endif
#if COGITOR_IOT_HAS_METRICS
    if (!addProp("{\"key\":\"metricsEnabled\",\"type\":\"boolean\",\"label\":\"Publish metrics\",\"default\":true}") ||
        !addProp("{\"key\":\"metricsPeriodS\",\"type\":\"number\",\"label\":\"Metrics period (s)\","
                 "\"min\":1,\"max\":3600,\"default\":10}")) {
        return "{}";
    }
#endif
#if COGITOR_IOT_HAS_OTA
    if (!addProp("{\"key\":\"otaEnabled\",\"type\":\"boolean\",\"label\":\"Accept OTA\",\"default\":true}")) {
        return "{}";
    }
#endif
#if COGITOR_IOT_HAS_ATTRS
    if (!addProp("{\"key\":\"attrsEnabled\",\"type\":\"boolean\","
                 "\"label\":\"Desired attributes\",\"default\":true}")) {
        return "{}";
    }
#endif

    if (len + 2 > sizeof(props)) {
        return "{}";
    }
    props[len++] = ']';
    props[len] = '\0';

    char out[1280];
    std::snprintf(out, sizeof(out),
                  "{\"kind\":\"builtin\",\"title\":\"Cogitor IoT Client\",\"abi\":2,"
                  "\"description\":\"Cloud features gated by compile-time + config; uses active transport\","
                  "\"softDepends\":[\"mqtt\",\"coap\"],"
                  "\"properties\":%s}",
                  props);
    return out;
}

embed::applet::Capability* resolveIot()
{
    return embed::ServiceRegistry::instance().getService<IotService>();
}

constexpr const char* kIotSoftDeps[] = {"mqtt", "coap", nullptr};

constexpr embed::applet::CapabilityDef kIot{
    "iot", embed::applet::Role::Core, "1.0.0", nullptr, kIotSoftDeps,
    iotManifest, 0, embed::applet::Backend::Service, false, resolveIot};

} // namespace

void registerIotApplet(embed::applet::Runtime& rt)
{
    (void)rt.addCapability(kIot);
}

} // namespace cogitor::iot
