#pragma once

#include "sdkconfig.h"

/// Compile-time applet / transport module flags (menuconfig → Embed Applets).
/// Disabled modules must not register factories, appear in reported.features /
/// apps / transport.available / script.langs, or be selectable via transport.set.
/// Script engines: feature "script" + "lang:lua" / "lang:wasm".

#if defined(CONFIG_EMBED_APPLET_MQTT) && CONFIG_EMBED_APPLET_MQTT
#define EMBED_APPLET_HAS_MQTT 1
#else
#define EMBED_APPLET_HAS_MQTT 0
#endif

#if defined(CONFIG_EMBED_APPLET_COAP) && CONFIG_EMBED_APPLET_COAP
#define EMBED_APPLET_HAS_COAP 1
#else
#define EMBED_APPLET_HAS_COAP 0
#endif

#if defined(CONFIG_EMBED_APPLET_METRICS) && CONFIG_EMBED_APPLET_METRICS
#define EMBED_APPLET_HAS_METRICS 1
#else
#define EMBED_APPLET_HAS_METRICS 0
#endif

#if defined(CONFIG_EMBED_APPLET_OTA) && CONFIG_EMBED_APPLET_OTA
#define EMBED_APPLET_HAS_OTA 1
#else
#define EMBED_APPLET_HAS_OTA 0
#endif

#if defined(CONFIG_EMBED_APPLET_LUA) && CONFIG_EMBED_APPLET_LUA
#define EMBED_APPLET_HAS_LUA 1
#else
#define EMBED_APPLET_HAS_LUA 0
#endif

#if defined(CONFIG_EMBED_APPLET_WASM) && CONFIG_EMBED_APPLET_WASM
#define EMBED_APPLET_HAS_WASM 1
#else
#define EMBED_APPLET_HAS_WASM 0
#endif

#if defined(CONFIG_EMBED_LED_STRIP) && CONFIG_EMBED_LED_STRIP
#define EMBED_APPLET_HAS_LED 1
#else
#define EMBED_APPLET_HAS_LED 0
#endif

#if !EMBED_APPLET_HAS_MQTT && !EMBED_APPLET_HAS_COAP
#error "At least one of EMBED_APPLET_MQTT / EMBED_APPLET_COAP must be enabled"
#endif
