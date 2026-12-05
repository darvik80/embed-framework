#include "embed_applet/builtin.hpp"
#include "embed_applet/modules.hpp"
#include "embed_applet/rpc_applet.hpp"
#include "embed_applet/runtime.hpp"
#include "embed_applet/uart_applet.hpp"

namespace embed::applet {

void registerDefaultBuiltins(Runtime& rt)
{
#if EMBED_APPLET_HAS_METRICS
    rt.registerFactory(std::make_unique<SimpleFactory>("metrics", Role::Normal, 2048));
#endif
#if EMBED_APPLET_HAS_OTA
    rt.registerFactory(std::make_unique<SimpleFactory>("ota", Role::Normal, 4096));
#endif
#if EMBED_APPLET_HAS_MQTT
    rt.registerFactory(std::make_unique<SimpleFactory>("mqtt", Role::Transport, 12288));
#endif
#if EMBED_APPLET_HAS_COAP
    rt.registerFactory(std::make_unique<SimpleFactory>("coap", Role::Transport, 16384));
#endif
#if EMBED_APPLET_HAS_LED
    rt.registerFactory(std::make_unique<SimpleFactory>("led", Role::Normal, 1024));
#endif
#if EMBED_APPLET_HAS_UART
    rt.registerFactory(std::make_unique<UartFactory>());
#endif
#if EMBED_APPLET_HAS_RPC
    rt.registerFactory(std::make_unique<RpcFactory>());
#endif
}

} // namespace embed::applet
