#include "embed_applet/runtime.hpp"
#include "embed_applet/modules.hpp"

#include <string>

namespace embed::applet {

namespace {

std::string mqttManifest()
{
    return R"({"kind":"builtin","title":"mqtt","abi":1})";
}

std::string coapManifest()
{
    return R"({"kind":"builtin","title":"coap","abi":1})";
}

std::string uartManifest()
{
    return R"({"kind":"builtin","title":"UART console","abi":1,"exports":[]})";
}

std::string rpcManifest()
{
    return R"({"kind":"builtin","title":"RPC console","abi":1,"exports":["cmd"]})";
}

constexpr CapabilityDef kMqtt{"mqtt", Role::Transport, "1.0.0", nullptr, nullptr,
                              mqttManifest, 12288, Backend::Transport};
constexpr CapabilityDef kCoap{"coap", Role::Transport, "1.0.0", nullptr, nullptr,
                              coapManifest, 16384, Backend::Transport};
constexpr CapabilityDef kUart{"uart", Role::Normal, "1.0.0", nullptr, nullptr,
                              uartManifest, 4096, Backend::Console};
constexpr CapabilityDef kRpc{"rpc", Role::Normal, "1.0.0", nullptr, nullptr,
                             rpcManifest, 2048, Backend::Console, true};

} // namespace

void registerDefaultBuiltins(Runtime& rt)
{
// NTP/logs/metrics/OTA live under cogitor iot applet (COGITOR_IOT_HAS_* + *Enabled).
#if EMBED_APPLET_HAS_MQTT
    (void)rt.addCapability(kMqtt);
#endif
#if EMBED_APPLET_HAS_COAP
    (void)rt.addCapability(kCoap);
#endif
// led / garland come from embed_extra::registerLedApplets (own strip hardware).
#if EMBED_APPLET_HAS_UART
    (void)rt.addCapability(kUart);
#endif
#if EMBED_APPLET_HAS_RPC
    (void)rt.addCapability(kRpc);
#endif
}

} // namespace embed::applet
