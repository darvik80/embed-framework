# libcoap 4.3.5 (BSD-2-Clause, see LICENSE), vendored unmodified except port/coap_config.h.
# Source list and config match the P1 spike that was built and measured on ESP32-S3
# (docs/embed-applets-plan.md §13). Only the client + DTLS-PSK paths are compiled in.

idf_component_register(
    SRCS
        "src/coap_address.c"
        "src/coap_asn1.c"
        "src/coap_async.c"
        "src/coap_block.c"
        "src/coap_cache.c"
        "src/coap_debug.c"
        "src/coap_dtls.c"
        "src/coap_encode.c"
        "src/coap_event.c"
        "src/coap_hashkey.c"
        "src/coap_io.c"
        "src/coap_layers.c"
        "src/coap_mbedtls.c"
        "src/coap_mem.c"
        "src/coap_net.c"
        "src/coap_netif.c"
        "src/coap_option.c"
        "src/coap_pdu.c"
        "src/coap_prng.c"
        "src/coap_resource.c"
        "src/coap_session.c"
        "src/coap_sha1.c"
        "src/coap_str.c"
        "src/coap_subscribe.c"
        "src/coap_threadsafe.c"
        "src/coap_time.c"
        "src/coap_tcp.c"
        "src/coap_ws.c"
        "src/coap_uri.c"
    INCLUDE_DIRS
        "include"
        "port"
    REQUIRES
        lwip
        mbedtls
        esp_timer
        freertos
)

# Upstream libcoap is not written for IDF's -Werror=format defaults.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-format)
