#include "embed_applet/builtin.hpp"
#include "embed_applet/runtime.hpp"

namespace embed::applet {

void registerDefaultBuiltins(Runtime& rt, bool ledEnabled)
{
    rt.registerFactory(std::make_unique<SimpleFactory>("metrics", Role::Normal, 2048));
    rt.registerFactory(std::make_unique<SimpleFactory>("ota", Role::Normal, 4096));
    rt.registerFactory(std::make_unique<SimpleFactory>("mqtt", Role::Transport, 12288));
    rt.registerFactory(std::make_unique<SimpleFactory>("coap", Role::Transport, 16384));
    if (ledEnabled) {
        rt.registerFactory(std::make_unique<SimpleFactory>("led", Role::Normal, 1024));
    }
}

} // namespace embed::applet
