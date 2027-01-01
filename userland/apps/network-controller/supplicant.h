/* SPDX-License-Identifier: Apache-2.0 */
#ifndef NETWORK_CONTROLLER_SUPPLICANT_H
#define NETWORK_CONTROLLER_SUPPLICANT_H
#include "model.h"

namespace nc {
inline constexpr char ProfileSaveError[] =
    N_("Cannot save this Wi-Fi network for automatic connection.");

/** @brief Check for a root-owned station control socket.
 * @param interface Validated station name. @return True when its socket exists.
 */
bool supplicant_present(const char *interface);
/** @brief Start the product's interface-scoped authentication service when needed.
 * @param interface Validated station name. @return True when a control socket is ready.
 */
bool supplicant_prepare(const char *interface);
/** @brief Authenticate an exact BSS and remember it when using the product service.
 * @param request Validated identity, explicit security policy and credentials.
 * @param error Writable diagnostic without credentials.
 * @param controls Trusted control-socket directory, overridable by isolated tests.
 * @param temporary Trusted private-client parent directory, overridable by tests.
 * @param profiles Private profile directory for tests with an overridden control socket.
 * @return True after the selected network reaches COMPLETED with its exact BSSID.
 * Failed or cancelled selections remove their profile and restore enabled networks.
 * Serializes selection and rollback per interface. A concurrent selector receives EBUSY.
 */
bool supplicant_connect(const Request &request, Text &error,
                        const char *controls = nullptr,
                        const char *temporary = "/run",
                        const char *profiles = nullptr);
/** @brief Disconnect a managed station through its existing authentication owner.
 * @param interface Validated station name. @param error Writable safe diagnostic.
 * @return True after the daemon accepts the disconnect command, or EBUSY while
 * another selector owns that interface's authentication transaction.
 */
bool supplicant_disconnect(const char *interface, Text &error);
}
#endif
