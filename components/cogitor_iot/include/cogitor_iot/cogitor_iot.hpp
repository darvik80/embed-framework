#pragma once

#include "embed_applet/modules.hpp"
#include "cogitor_iot/iot_features.hpp"

#include "cogitor_iot/credentials.hpp"
#include "cogitor_iot/credential_store.hpp"
#include "cogitor_iot/settings.hpp"
#include "cogitor_iot/config_portal_service.hpp"
#include "cogitor_iot/topic_strings.hpp"
#include "cogitor_iot/topics.hpp"
#include "cogitor_iot/telemetry.hpp"
#include "cogitor_iot/attributes.hpp"
#include "cogitor_iot/rpc_params.hpp"
#include "cogitor_iot/rpc_registry.hpp"
#include "cogitor_iot/iot_transport.hpp"
#if EMBED_APPLET_HAS_MQTT
#include "cogitor_iot/mqtt_transport.hpp"
#endif
#if EMBED_APPLET_HAS_COAP
#include "cogitor_iot/coap_transport.hpp"
#endif
#include "cogitor_iot/cogitor_iot_service.hpp"
#if COGITOR_IOT_HAS_METRICS
#include "cogitor_iot/metrics_telemetry_bridge.hpp"
#endif
#include "cogitor_iot/device_info_service.hpp"
#if COGITOR_IOT_HAS_OTA
#include "cogitor_iot/ota_service.hpp"
#endif
#if COGITOR_IOT_HAS_NTP
#include "cogitor_iot/ntp_service.hpp"
#endif
#if COGITOR_IOT_HAS_LOGS
#include "cogitor_iot/log_service.hpp"
#endif
#include "cogitor_iot/applet_rpc.hpp"
#include "cogitor_iot/device_rpc.hpp"
#include "cogitor_iot/iot_applet.hpp"
