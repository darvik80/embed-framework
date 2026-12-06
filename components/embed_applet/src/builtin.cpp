#include "embed_applet/builtin.hpp"
#include "embed_applet/modules.hpp"
#include "embed_applet/rpc_applet.hpp"
#include "embed_applet/runtime.hpp"
#include "embed_applet/uart_applet.hpp"

namespace embed::applet {

void registerDefaultBuiltins(Runtime& rt)
{
// NTP/logs/metrics/OTA live under cogitor iot applet (COGITOR_IOT_HAS_* + *Enabled).
#if EMBED_APPLET_HAS_MQTT
    rt.registerFactory(std::make_unique<SimpleFactory>("mqtt", Role::Transport, 12288));
#endif
#if EMBED_APPLET_HAS_COAP
    rt.registerFactory(std::make_unique<SimpleFactory>("coap", Role::Transport, 16384));
#endif
// led / garland registered from embed_extra::registerLedApplets (owns strips).
#if EMBED_APPLET_HAS_UART
    rt.registerFactory(std::make_unique<UartFactory>());
#endif
#if EMBED_APPLET_HAS_RPC
    rt.registerFactory(std::make_unique<RpcFactory>());
#endif
}

} // namespace embed::applet
