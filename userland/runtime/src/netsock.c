/* Linux network information and POSIX sockets. */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <reliefos/http.h>
#include <reliefos/net.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/ip_icmp.h>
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

int reliefos_net_config(struct reliefos_net_config *config)
{
    if (!config) { errno = EINVAL; return -1; }
    struct ifaddrs *interfaces;
    if (getifaddrs(&interfaces) < 0) return -1;
    *config = (struct reliefos_net_config){0};
    char route_if[IFNAMSIZ] = "";
    FILE *routes = fopen("/proc/net/route", "re");
    if (routes) {
        char line[512], name[IFNAMSIZ];
        unsigned dest, gateway, flags, metric, best_metric = 0;
        while (fgets(line, sizeof(line), routes)) {
            if (sscanf(line, "%15s %x %x %x %*u %*u %u", name, &dest, &gateway, &flags, &metric) != 5 ||
                dest || (flags & (RTF_UP | RTF_GATEWAY)) != (RTF_UP | RTF_GATEWAY)) continue;
            if (*route_if && metric >= best_metric) continue;
            best_metric = metric;
            strcpy(route_if, name);
            config->gateway_ip = ntohl(gateway);
        }
        fclose(routes);
    }
    const struct ifaddrs *selected = NULL;
    for (const struct ifaddrs *entry = interfaces; entry; entry = entry->ifa_next) {
        if (entry->ifa_flags & IFF_LOOPBACK) continue;
        config->flags |= RELIEFOS_NET_CONFIG_FLAG_PRESENT;
        if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET ||
            !(entry->ifa_flags & IFF_UP)) continue;
        if (!selected) selected = entry;
        if (!strcmp(entry->ifa_name, route_if)) { selected = entry; break; }
    }
    if (selected) {
        config->flags |= RELIEFOS_NET_CONFIG_FLAG_ACTIVE;
        config->local_ip = ntohl(((struct sockaddr_in *)selected->ifa_addr)->sin_addr.s_addr);
        if (selected->ifa_netmask)
            config->subnet_mask = ntohl(((struct sockaddr_in *)selected->ifa_netmask)->sin_addr.s_addr);
        int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        if (fd >= 0) {
            struct ifreq req = {0};
            snprintf(req.ifr_name, sizeof(req.ifr_name), "%s", selected->ifa_name);
            if (ioctl(fd, SIOCGIFHWADDR, &req) == 0)
                memcpy(config->mac, req.ifr_hwaddr.sa_data, sizeof(config->mac));
            close(fd);
        }
    }
    freeifaddrs(interfaces);
    FILE *resolver = fopen("/etc/resolv.conf", "re");
    if (resolver) {
        char line[512], word[32], host[64];
        struct in_addr address;
        while (fgets(line, sizeof(line), resolver)) {
            if (sscanf(line, "%31s %63s", word, host) == 2 && !strcmp(word, "nameserver") &&
                inet_pton(AF_INET, host, &address) == 1) {
                config->dns_ip = ntohl(address.s_addr);
                break;
            }
        }
        fclose(resolver);
    }
    return 0;
}

static int64_t ping_milliseconds(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) < 0) return -1;
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static uint16_t echo_checksum(const unsigned char *data, size_t length)
{
    unsigned sum = 0;
    for (size_t i = 0; i < length; i += 2)
        sum += ((unsigned)data[i] << 8) | data[i + 1];
    while (sum >> 16) sum = (sum & 65535u) + (sum >> 16);
    return htons((uint16_t)~sum);
}

int reliefos_net_ping(uint32_t target_ip, uint32_t timeout_ms, struct reliefos_net_ping *result)
{
    if (!result) { errno = EINVAL; return -1; }
    *result = (struct reliefos_net_ping){.target_ip = target_ip, .timeout_ms = timeout_ms,
                                       .status = RELIEFOS_NET_STATUS_BAD_ARGUMENT};
    if (!target_ip || target_ip == UINT32_MAX) return 0;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_ICMP);
    bool raw = fd < 0;
    if (raw) fd = socket(AF_INET, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_ICMP);
    if (fd < 0) return -1;

    struct sockaddr_in peer = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(target_ip)};
    int64_t start = ping_milliseconds();
    int ret = -1;
    if (start < 0) goto out;
    struct icmphdr echo = {.type = ICMP_ECHO,
        .un.echo = {.id = htons((uint16_t)getpid()), .sequence = htons((uint16_t)start)}};
    result->sequence = ntohs(echo.un.echo.sequence);
    echo.checksum = echo_checksum((const unsigned char *)&echo, sizeof(echo));
    result->status = RELIEFOS_NET_STATUS_TX_FAILED;
    if (sendto(fd, &echo, sizeof(echo), 0, (void *)&peer, sizeof(peer)) < 0) goto out;
    result->sent = 1;
    if (!timeout_ms) timeout_ms = RELIEFOS_NET_DEFAULT_TIMEOUT_MS;
    if (timeout_ms > RELIEFOS_NET_MAX_TIMEOUT_MS) timeout_ms = RELIEFOS_NET_MAX_TIMEOUT_MS;
    int64_t deadline = start + timeout_ms;
    result->status = RELIEFOS_NET_STATUS_ECHO_TIMEOUT;
    for (;;) {
        int64_t now = ping_milliseconds();
        if (now < 0) goto out;
        if (now >= deadline) break;
        struct pollfd wait = {.fd = fd, .events = POLLIN};
        int ready = poll(&wait, 1, (int)(deadline - now));
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) goto out;
        if (!ready) break;
        unsigned char packet[128];
        struct sockaddr_in source = {0};
        socklen_t addrlen = sizeof(source);
        ssize_t length = recvfrom(fd, packet, sizeof(packet), 0, (void *)&source, &addrlen);
        if (length < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (length < 0) goto out;
        if (!length || source.sin_addr.s_addr != peer.sin_addr.s_addr) continue;
        unsigned offset = raw ? (packet[0] & 15u) * 4u : 0;
        if ((raw && (offset < 20 || packet[0] >> 4 != 4)) ||
            (size_t)length < offset + sizeof(echo)) continue;
        struct icmphdr reply;
        memcpy(&reply, packet + offset, sizeof(reply));
        if (reply.type != ICMP_ECHOREPLY || reply.code ||
            (raw && reply.un.echo.id != echo.un.echo.id) ||
            reply.un.echo.sequence != echo.un.echo.sequence) continue;
        int64_t end = ping_milliseconds();
        if (end < 0) goto out;
        result->received = 1;
        result->status = RELIEFOS_NET_STATUS_OK;
        result->rtt_ms = (uint32_t)(end - start);
        break;
    }
    ret = 0;
out:
    {
        int error = errno;
        close(fd);
        errno = error;
    }
    return ret;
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
    FILE *file = fopen("/proc/net/tcp", "re");
    if (!file) return -1;
    *out_count = 0;
    char line[512];
    while (fgets(line, sizeof(line), file)) {
        unsigned local, lport, remote, rport, state;
        if (sscanf(line, " %*u: %8x:%4x %8x:%4x %2x",
                   &local, &lport, &remote, &rport, &state) != 5) continue;
        struct reliefos_net_connection_info row = {
            .local_ip = ntohl(local), .remote_ip = ntohl(remote),
            .local_port = lport, .remote_port = rport,
            .state = state == 1 ? RELIEFOS_NET_TCP_ESTABLISHED :
                     state == 2 ? RELIEFOS_NET_TCP_SYN_SENT :
                     state == 6 ? RELIEFOS_NET_TCP_TIME_WAIT : RELIEFOS_NET_TCP_CLOSED,
        };
        if (*out_count < capacity) entries[*out_count] = row;
        ++*out_count;
    }
    int ret = ferror(file) ? -1 : 0, error = errno;
    fclose(file);
    errno = error;
    return ret;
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
