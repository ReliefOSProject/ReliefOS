/* Credential-checked diagnostics and the standard AF_INET data plane. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <errno.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <reliefos/http.h>
#include <reliefos/net.h>
#include <reliefos/net_control.h>
#include <netdb.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <reliefos/unix_ipc.h>
#include <poll.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <time.h>
#include <unistd.h>

static void net_copy_text(char *dst, uint32_t capacity, const char *src)
{
    uint32_t i = 0;
    if (!dst || !capacity) return;
    while (src && src[i] && i + 1u < capacity) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

/* Use the kernel's credential-checked interface for native diagnostics. */
static int net_control(struct reliefos_net_control *control)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    control->version = RELIEFOS_NET_CONTROL_VERSION;
    int ret = ioctl(fd, RELIEFOS_NET_CONTROL_IOCTL, control), error = errno;
    close(fd);
    if (!ret && control->result < 0) { error = -control->result; ret = -1; }
    errno = error;
    return ret;
}

int reliefos_net_config(struct reliefos_net_config *config)
{
    if (!config) { errno = EINVAL; return -1; }
    struct reliefos_net_control control = {.operation = RELIEFOS_NET_CONTROL_CONFIG};
    if (net_control(&control) < 0) return -1;
    *config = control.data.config;
    return 0;
}

int reliefos_net_ping(uint32_t target_ip, uint32_t timeout_ms, struct reliefos_net_ping *result)
{
    if (!result) { errno = EINVAL; return -1; }
    struct reliefos_net_control control = {.operation = RELIEFOS_NET_CONTROL_PING,
        .data.ping = {.target_ip = target_ip, .timeout_ms = timeout_ms}};
    if (net_control(&control) < 0) return -1;
    *result = control.data.ping;
    return 0;
}

int reliefos_net_dns_resolve(const char *name, uint32_t timeout_ms, struct reliefos_net_dns *result)
{
    if (!name || !result) { errno = EINVAL; return -1; }
    *result = (struct reliefos_net_dns){.timeout_ms = timeout_ms};
    net_copy_text(result->name, sizeof(result->name), name);
    struct addrinfo hint = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *list = NULL;
    int error = getaddrinfo(name, NULL, &hint, &list);
    for (struct addrinfo *entry = list; entry && result->address_count < RELIEFOS_NET_DNS_MAX_ADDRESSES; entry = entry->ai_next)
        if (entry->ai_family == AF_INET)
            result->addresses[result->address_count++] = ntohl(((struct sockaddr_in *)entry->ai_addr)->sin_addr.s_addr);
    if (list) freeaddrinfo(list);
    result->status = !error && result->address_count ? RELIEFOS_NET_STATUS_OK : RELIEFOS_NET_STATUS_DNS_NO_ANSWER;
    return 0;
}

int reliefos_net_connections(struct reliefos_net_connection_info *entries, uint32_t capacity, uint32_t *out_count)
{
    if (!out_count || (!entries && capacity)) { errno = EINVAL; return -1; }
    struct reliefos_net_control control = {.operation = RELIEFOS_NET_CONTROL_CONNECTIONS};
    if (net_control(&control) < 0) return -1;
    *out_count = control.data.connections.count;
    uint32_t count = *out_count < capacity ? *out_count : capacity;
    if (count) memcpy(entries, control.data.connections.entries, count * sizeof(*entries));
    return 0;
}

static int parse_ipv4_literal(const char *text, uint32_t *network_value)
{
    uint32_t host = 0;
    if (!text || !network_value) return 0;
    for (uint32_t octet = 0; octet < 4u; ++octet) {
        uint32_t value = 0;
        uint32_t digits = 0;
        while (*text >= '0' && *text <= '9') {
            value = value * 10u + (uint32_t)(*text - '0');
            if (value > 255u) return 0;
            ++text;
            ++digits;
        }
        if (!digits) return 0;
        host = (host << 8) | value;
        if (octet != 3u) {
            if (*text != '.') return 0;
            ++text;
        }
    }
    if (*text) return 0;
    *network_value = ((host & 0xffu) << 24) | ((host & 0xff00u) << 8) |
                     ((host & 0xff0000u) >> 8) | ((host & 0xff000000u) >> 24);
    return 1;
}

int reliefos_socket_tcp(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    return fd;
}

int reliefos_socket_connect(int socket_fd, const char *host, uint32_t port,
                          uint32_t timeout_ms,
                          struct reliefos_net_socket_connect *result)
{
    struct sockaddr_in address;
    uint32_t network_ip = 0;
    if (!host || !result || socket_fd < 0) {
        errno = EINVAL;
        return -1;
    }
    memset(result, 0, sizeof(*result));
    result->socket = socket_fd;
    result->port = port;
    result->timeout_ms = timeout_ms;
    result->status = RELIEFOS_NET_STATUS_TCP_FAILED;
    net_copy_text(result->host, sizeof(result->host), host);
    if (!parse_ipv4_literal(host, &network_ip)) {
        struct reliefos_net_dns dns;
        uint32_t i = 0;
        if (reliefos_net_dns_resolve(host, timeout_ms, &dns) < 0 ||
            dns.status != RELIEFOS_NET_STATUS_OK || dns.address_count == 0) {
            result->status = dns.status ? dns.status : RELIEFOS_NET_STATUS_DNS_FAILED;
            return -1;
        }
        network_ip = htonl(dns.addresses[0]);
        (void)i;
    }
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)port);
    address.sin_addr.s_addr = network_ip;
    if (connect(socket_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        result->status = RELIEFOS_NET_STATUS_TCP_FAILED;
        return -1;
    }
    result->status = RELIEFOS_NET_STATUS_OK;
    result->remote_ip = ntohl(network_ip);
    return 0;
}

long reliefos_socket_send(int socket_fd, const void *buffer, uint32_t length,
                        uint32_t timeout_ms, uint32_t *status)
{
    ssize_t sent;
    (void)timeout_ms;
    if (status) *status = RELIEFOS_NET_STATUS_TCP_FAILED;
    if (length && !buffer) {
        if (status) *status = RELIEFOS_NET_STATUS_BAD_ARGUMENT;
        return -1;
    }
    sent = send(socket_fd, buffer, length, 0);
    if (sent < 0) {
        if (status) *status = RELIEFOS_NET_STATUS_TCP_FAILED;
        return -1;
    }
    if (status) *status = RELIEFOS_NET_STATUS_OK;
    return (long)sent;
}

long reliefos_socket_recv(int socket_fd, void *buffer, uint32_t length,
                        uint32_t timeout_ms, uint32_t *status)
{
    ssize_t got;
    (void)timeout_ms;
    if (status) *status = RELIEFOS_NET_STATUS_TCP_FAILED;
    if (length && !buffer) {
        if (status) *status = RELIEFOS_NET_STATUS_BAD_ARGUMENT;
        return -1;
    }
    got = recv(socket_fd, buffer, length, 0);
    if (got < 0) {
        if (status) *status = RELIEFOS_NET_STATUS_TCP_FAILED;
        return -1;
    }
    if (status) *status = RELIEFOS_NET_STATUS_OK;
    return (long)got;
}

int reliefos_socket_close(int socket_fd)
{
    return close(socket_fd);
}

int reliefos_net_http_get(const char *host, const char *path, uint32_t port,
                        uint32_t timeout_ms, struct reliefos_net_http_get *result)
{
    char url[RELIEFOS_NET_HOSTNAME_LEN + RELIEFOS_NET_HTTP_PATH_LEN + 16];
    struct reliefos_http_response response;
    memset(url, 0, sizeof(url));
    (void)snprintf(url, sizeof(url), "http://%s:%u%s", host, port ? port : 80,
                   path && path[0] ? path : "/");
    memset(&response, 0, sizeof(response));
    if (reliefos_http_get(url, timeout_ms, result->response,
                        sizeof(result->response), 0, 0, &response) < 0) {
        return -1;
    }
    result->status = response.net_status;
    result->http_status = response.http_status;
    result->response_len = response.body_len < sizeof(result->response)
                               ? response.body_len
                               : sizeof(result->response) - 1u;
    result->response[result->response_len] = 0;
    return response.net_status == RELIEFOS_NET_STATUS_OK ? 0 : -1;
}
