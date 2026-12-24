// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515): BSD ifnet link-quality metric (LQM) mapping for the
// WCN7750 802.11 interface.
//
// Zero kernel dependency on purpose: the kernel driver (Opd2515WifiNet.cpp) and the
// host unit suite (tests/wifi_host_test.cpp) compile this exact file, per AGENTS.md
// "real shared-source host unit test" rule.
//
// Why this exists: en0 publishes an 802.11 medium (kIOMediumIEEE80211Auto,
// Opd2515Ethernet.cpp:744) and IOEthernetInterface only sets a link quality for the
// Ethernet media types, so configd kept publishing "LinkQuality: off" and apsd never
// connected (same defect as OnePlus Pad 2 Pro #190).
//
// Threshold provenance (independent sources, not this code's own output):
//   -75 dBm  macOS starts looking for a roam candidate at this RSSI (Apple, "Wi-Fi
//            roaming support in iOS and macOS", HT206207) -> everything at or above
//            it is reported GOOD.
//   -82 dBm  802.11 minimum receiver sensitivity for 20 MHz MCS 0
//            (IEEE 802.11-2020 Table 17-18 / 21-26) -> below it the link is only
//            MINIMALLY_VIABLE.
// Value set mirrors XNU's IFNET_LQM_THRESH_* (net/if_private.h:344-351).
#ifndef OPD2515_LINK_QUALITY_H
#define OPD2515_LINK_QUALITY_H

#include <stdint.h>

namespace opd2515_lqm {

// Mirrors IFNET_LQM_THRESH_* (SDK net/if_private.h:344-351). kLqmUnknown is used
// locally as the "never reported yet" sentinel and is never handed to the kernel;
// kLqmAbort is listed for completeness and is NEVER reported, because XNU tears down
// established TCP connections once an interface reports it.
enum : int32_t {
    kLqmOff             = -2,
    kLqmUnknown         = -1,
    kLqmAbort           = 10,
    kLqmMinimallyViable = 20,
    kLqmPoor            = 50,
    kLqmGood            = 100,
};

// macOS roam trigger; at or above this RSSI the link is reported GOOD.
constexpr int32_t kMacRoamTriggerDbm = -75;
// 802.11 20 MHz MCS 0 minimum receiver sensitivity.
constexpr int32_t kMcs0SensitivityDbm = -82;

// `authorized` is true only once the peer is authorized on the firmware side, i.e. the
// WPA2/WPA3 4-way handshake completed (Opd2515Wpa2.h:915 handshakeDone) or the network
// is open. `rssiDbm == 0` means "no measurement yet" (the driver zeroes it while the
// radio is off or the link is suppressed) and must not be read as a 0 dBm signal.
inline int32_t linkQuality(bool authorized, int32_t rssiDbm)
{
    if (!authorized) return kLqmOff;
    if (rssiDbm == 0 || rssiDbm >= kMacRoamTriggerDbm) return kLqmGood;
    return rssiDbm >= kMcs0SensitivityDbm ? kLqmPoor : kLqmMinimallyViable;
}

} // namespace opd2515_lqm

#endif // OPD2515_LINK_QUALITY_H
