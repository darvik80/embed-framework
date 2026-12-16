#include "embed_ble/ble_service.hpp"
#include "sdkconfig.h"

#include "embed/registry.hpp"

#include <string>

namespace embed {

namespace {

std::string bleManifest()
{
    return R"json({"kind":"builtin","title":"BLE peripheral","abi":1,)json"
           R"json("description":"GATT provision FFE0 + console FFF0 (BleService / BleBridgeService)"})json";
}

applet::Capability* resolveBle()
{
    return ServiceRegistry::instance().getService<BleService>();
}

constexpr applet::CapabilityDef kBle{"ble", applet::Role::Normal, "1.0.0", nullptr, nullptr,
                                     bleManifest, 4096, applet::Backend::Service, false,
                                     resolveBle};

} // namespace

void registerBleApplets(applet::Runtime& rt)
{
#if defined(CONFIG_EMBED_APPLET_BLE) && CONFIG_EMBED_APPLET_BLE
    (void)rt.addCapability(kBle);
#else
    (void)rt;
#endif
}

} // namespace embed
