/*
 * coap_config.h -- ESP-IDF configuration for libcoap 4.3.5 (POSIX/BSD sockets
 * over lwIP, mbedTLS DTLS). Spike for embed-framework P1.
 *
 * WITH_LWIP is deliberately NOT defined: the raw lwIP backend needs lwIP
 * memp pools (MEMP_COAP_*) that ESP-IDF's lwipopts.h does not provide.
 */
#ifndef COAP_CONFIG_H_
#define COAP_CONFIG_H_

/* Upstream ESP-IDF code path (lwIP netif multicast, no ioctl/pktinfo). */
#define ESPIDF_VERSION "5.5.1"
#define COAP_WITH_LIBMBEDTLS 1
#define COAP_IPV4_SUPPORT 1
#define COAP_IPV6_SUPPORT 0
#define COAP_CONSTRAINED_STACK 1
#define COAP_DISABLE_TCP 1
#define COAP_ASYNC_SUPPORT 1
#define COAP_WITH_OBSERVE_PERSIST 0
#define COAP_WS_SUPPORT 0
#define COAP_Q_BLOCK_SUPPORT 0
#define COAP_THREAD_SAFE 0
#define COAP_THREAD_RECURSIVE_CHECK 0
#define COAP_CLIENT_SUPPORT 1
#define COAP_SERVER_SUPPORT 1
#define COAP_OSCORE_SUPPORT 0

#define PACKAGE_NAME "libcoap"
#define PACKAGE_VERSION "4.3.5"
#define PACKAGE_STRING "libcoap 4.3.5"
#define PACKAGE_TARNAME "libcoap"
#define PACKAGE_URL ""
#define PACKAGE_BUGREPORT "libcoap-developers@lists.sourceforge.net"

#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STDIO_H 1
#define HAVE_STRING_H 1
#define HAVE_STRINGS_H 1
#define HAVE_ERRNO_H 1
#define HAVE_LIMITS_H 1
#define HAVE_TIME_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_SELECT_H 1
#define HAVE_SYS_SOCKET_H 1
#define HAVE_SYS_IOCTL_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_NETINET_IN_H 1
#define HAVE_ARPA_INET_H 1
#define HAVE_NETDB_H 1
#define HAVE_UNISTD_H 1
#define HAVE_MEMSET 1
#define HAVE_STRNLEN 1
#define HAVE_STRCASECMP 1
#define HAVE_GETADDRINFO 1
#define HAVE_SELECT 1
#define HAVE_SOCKET 1
#define HAVE_RANDOM 1
#define HAVE_MALLOC 1

/* lwIP exposes sockets but not the IPv6 pktinfo option names; libcoap's POSIX
 * path requires one of them at compile time. Spike does not use ancillary data. */
#include <netinet/in.h>
#ifndef IPV6_RECVPKTINFO
#define IPV6_RECVPKTINFO 49
#endif

/* lwIP/ESP-IDF netdb does not declare gai_strerror; used only for error text. */
#include <netdb.h>
#ifndef gai_strerror
static inline const char *coap_gai_strerror_shim(int ecode)
{
    (void)ecode;
    return "getaddrinfo error";
}
#define gai_strerror coap_gai_strerror_shim
#endif

#endif /* COAP_CONFIG_H_ */
