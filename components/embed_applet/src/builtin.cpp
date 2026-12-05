#include "embed_applet/builtin.hpp"
#include "embed_applet/modules.hpp"
#include "embed_applet/runtime.hpp"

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
#if EMBED_APPLET_HAS_LUA
    // Engine capability marker (scripts themselves are Kind::Script instances).
    rt.registerFactory(std::make_unique<SimpleFactory>("lua", Role::Normal, 0));
#endif
#if EMBED_APPLET_HAS_WASM
    // Capability stub until a WASM runtime is vendored.
    rt.registerFactory(std::make_unique<SimpleFactory>("wasm", Role::Normal, 0));
#endif
}

} // namespace embed::applet
