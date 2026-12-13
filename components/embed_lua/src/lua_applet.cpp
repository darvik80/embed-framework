#include "embed_lua/lua_applet.hpp"
#include "embed_lua/lua_service.hpp"
#include "embed_lua/lua_source.hpp"

#include "cogitor_iot/applet_rpc.hpp"

#include "embed/registry.hpp"
#include "sdkconfig.h"

#include <string>

namespace embed {

namespace {

std::string luaManifest()
{
    return LuaService::manifestJson();
}

applet::Capability* resolveLua()
{
    return ServiceRegistry::instance().getService<LuaService>();
}

constexpr const char* kLuaSoftDeps[] = {"led", "iot", nullptr};

constexpr applet::CapabilityDef kLua{"lua", applet::Role::Normal, "1.0.0", nullptr,
                                     kLuaSoftDeps, luaManifest, 0,
                                     applet::Backend::Service, false, resolveLua};

bool onLuaSourceExtra(cogitor::iot::IotService& iot,
                      std::string_view id,
                      const cogitor::iot::RpcParams& p,
                      void*)
{
    return embed::lua::handleSourceRpc(iot, id, p);
}

} // namespace

void registerLuaApplet(applet::Runtime& rt)
{
#if defined(CONFIG_EMBED_APPLET_LUA) && CONFIG_EMBED_APPLET_LUA
    (void)rt.addCapability(kLua);
    cogitor::iot::setAppletExtraHandler(&onLuaSourceExtra, nullptr);
#else
    (void)rt;
#endif
}

} // namespace embed
