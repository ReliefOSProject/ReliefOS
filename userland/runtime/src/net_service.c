/* Versioned network-service SDK compatibility layer. The device channel is
 * gone; queries use the credential-checked kernel network-control interface. */
#include <reliefos/net.h>
#include <reliefos/net_service.h>
#include <errno.h>

int net_service_config(net_service_config_t *config)
{
    return reliefos_net_config(config);
}

int net_service_ping(uint32_t target_ip, uint32_t timeout_ms,
                     net_service_ping_t *result)
{
    return reliefos_net_ping(target_ip, timeout_ms, result);
}

int net_service_dns_resolve(const char *name, uint32_t timeout_ms,
                            net_service_dns_t *result)
{
    return reliefos_net_dns_resolve(name, timeout_ms, result);
}

int net_service_connections(net_service_connection_info_t *entries,
                            uint32_t capacity, uint32_t *out_count)
{
    return reliefos_net_connections(entries, capacity, out_count);
}
