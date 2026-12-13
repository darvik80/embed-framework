#include "embed_extra/led_applet.hpp"
#include "embed_extra/garland_service.hpp"
#include "embed_extra/led_strip_service.hpp"
#include "sdkconfig.h"

#include "embed/registry.hpp"

#include <string>

namespace embed {

namespace {

std::string ledManifest()
{
    return "{\"kind\":\"builtin\",\"title\":\"LED strips\",\"abi\":1,"
           "\"description\":\"WS2812 attach/detach/set via RPC; owned by this applet\","
           "\"exports\":[\"led_attach\",\"led_detach\",\"led_list\",\"set_led\"]}";
}

std::string garlandManifest()
{
    return GarlandService::manifestJson();
}

applet::Capability* resolveLed()
{
    return ServiceRegistry::instance().getService<LedStripService>();
}

applet::Capability* resolveGarland()
{
    return ServiceRegistry::instance().getService<GarlandService>();
}

constexpr applet::CapabilityDef kLed{"led", applet::Role::Normal, "1.1.0", nullptr, nullptr,
                                     ledManifest, 0, applet::Backend::Service, false, resolveLed};

constexpr applet::CapabilityDef kGarland{"garland", applet::Role::Normal, "1.0.1", "led",
                                         nullptr, garlandManifest, 0,
                                         applet::Backend::Service, false, resolveGarland};

} // namespace

void registerLedApplets(applet::Runtime& rt)
{
#if defined(CONFIG_EMBED_LED_STRIP) && CONFIG_EMBED_LED_STRIP
    (void)rt.addCapability(kLed);
#if !defined(CONFIG_EMBED_APPLET_GARLAND) || CONFIG_EMBED_APPLET_GARLAND
    (void)rt.addCapability(kGarland);
#endif
#endif
}

} // namespace embed
