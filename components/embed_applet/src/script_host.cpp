#include "embed_applet/script_host.hpp"

namespace embed::script {

namespace {
HostHooks g_hooks{};
}

void setHostHooks(const HostHooks& hooks) { g_hooks = hooks; }
HostHooks& hostHooks() { return g_hooks; }

} // namespace embed::script
