// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel-dependency Low Power Mode <-> ThermalProfile bridge for OPD2515.
//
// Shared directly between:
//   - board/opd2515/package/Opd2515ThermalPower.cpp  (kern.opd2515.lpm sysctl)
//   - userland/opd-lpmd/opd-lpmd.mm                  (LaunchDaemon)
//
// Mapping (does NOT encode governor / thermal-cap math):
//   lpm=1 -> conservative profile (kThermalProfileBalanced = 0)
//   lpm=0 -> restore the user profile captured on the 0->1 edge
//
// Debounce is edge-coalesce only (zero timers): identical consecutive
// NSProcessInfo observations do not emit another sysctl write.
#ifndef OPD2515_LPM_BRIDGE_H
#define OPD2515_LPM_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

namespace opd2515_lpm_bridge {

inline constexpr const char *kLpmSysctlName = "kern.opd2515.lpm";

inline constexpr int32_t  kLpmOff = 0;
inline constexpr int32_t  kLpmOn  = 1;

// Must remain equal to opd2515_power::kThermalProfileBalanced.
inline constexpr uint32_t kLpmConservativeProfile = 0u;
inline constexpr uint32_t kLpmProfileMax          = 2u; // Balanced / Perf / Legacy

// Host-stable stand-in for EINVAL so this header never includes kernel errno.h.
inline constexpr int kLpmStatusOk      = 0;
inline constexpr int kLpmStatusInvalid = 22;

inline bool lpmValueIsValid(int32_t v) {
    return v == kLpmOff || v == kLpmOn;
}

inline uint32_t lpmClampProfile(uint32_t p) {
    return (p > kLpmProfileMax) ? kLpmConservativeProfile : p;
}

inline uint32_t lpmTargetProfile(int32_t lpmOn, uint32_t savedUserProfile) {
    if (lpmOn != kLpmOff) return kLpmConservativeProfile;
    return lpmClampProfile(savedUserProfile);
}

// ---------------------------------------------------------------------------
// Kernel sysctl write state machine
// ---------------------------------------------------------------------------
struct LpmKernelState {
    uint32_t lpmOn;             // 0/1 currently applied
    uint32_t savedUserProfile;  // profile captured on the 0->1 edge
    uint32_t savedValid;        // 1 once a user profile has been snapshotted
};

struct LpmKernelDecision {
    int      error;             // kLpmStatusOk or kLpmStatusInvalid
    uint32_t newLpmOn;
    uint32_t applyProfile;      // 1 = caller should set_profile(profile)
    uint32_t profile;
    uint32_t saveUserProfile;   // 1 = snapshot current user profile
    uint32_t savedUserProfile;
};

inline LpmKernelDecision lpmEvaluateWrite(const LpmKernelState &st,
                                          int32_t requestedLpm,
                                          uint32_t currentProfile) {
    LpmKernelDecision d = {};
    d.newLpmOn = st.lpmOn;
    if (!lpmValueIsValid(requestedLpm)) {
        d.error = kLpmStatusInvalid;
        return d;
    }
    const uint32_t want = static_cast<uint32_t>(requestedLpm);
    const uint32_t cur  = lpmClampProfile(currentProfile);
    d.newLpmOn = want;
    if (want == st.lpmOn) {
        return d;
    }
    if (want == static_cast<uint32_t>(kLpmOn)) {
        d.saveUserProfile  = 1u;
        d.savedUserProfile = cur;
        const uint32_t target = kLpmConservativeProfile;
        if (cur != target) {
            d.applyProfile = 1u;
            d.profile      = target;
        }
        return d;
    }
    // 1 -> 0: restore the profile captured at LPM enter.
    const uint32_t restored = st.savedValid ? lpmClampProfile(st.savedUserProfile) : cur;
    if (restored != cur) {
        d.applyProfile = 1u;
        d.profile      = restored;
    }
    return d;
}

inline void lpmCommitWrite(LpmKernelState *st, const LpmKernelDecision &d) {
    if (st == nullptr || d.error != kLpmStatusOk) return;
    st->lpmOn = d.newLpmOn;
    if (d.saveUserProfile) {
        st->savedUserProfile = d.savedUserProfile;
        st->savedValid       = 1u;
    }
}

// ---------------------------------------------------------------------------
// Manual kern.opd2515.thermal_profile write while LPM is latched
// ---------------------------------------------------------------------------
// thermal_profile applies immediately (existing ABI, 0=Balanced / 1=Perf /
// 2=Legacy). If macOS Low Power Mode currently holds lpm=1, the 1->0 restore
// MUST NOT roll back this explicit user choice — otherwise exiting Low Power
// Mode would silently revive the pre-LPM snapshot and swallow the tap.
//
// While lpm=1 we therefore overwrite savedUserProfile with the requested
// value (and mark savedValid). We do NOT clear lpmOn: the LaunchDaemon still
// owns the LPM latch; we only retarget what lpm=0 will restore.
// While lpm=0 this is a no-op: the next 0->1 edge snapshots currentProfile.
struct LpmUserProfileDecision {
    uint32_t updateSaved;       // 1 = rewrite savedUserProfile
    uint32_t savedUserProfile;
};

inline LpmUserProfileDecision lpmEvaluateUserProfileWrite(const LpmKernelState &st,
                                                          uint32_t requestedProfile) {
    LpmUserProfileDecision d = {};
    const uint32_t p = lpmClampProfile(requestedProfile);
    if (st.lpmOn == static_cast<uint32_t>(kLpmOn)) {
        d.updateSaved       = 1u;
        d.savedUserProfile  = p;
    }
    return d;
}

inline void lpmCommitUserProfileWrite(LpmKernelState *st, const LpmUserProfileDecision &d) {
    if (st == nullptr || d.updateSaved == 0u) return;
    st->savedUserProfile = d.savedUserProfile;
    st->savedValid       = 1u;
}

// ---------------------------------------------------------------------------
// Userland notification debounce (edge coalesce, zero timers)
// ---------------------------------------------------------------------------
struct LpmDebounceState {
    int32_t lastObserved;   // -1 = none yet
    int32_t lastCommitted;  // -1 = no successful sysctl write yet
};

struct LpmDebounceDecision {
    bool    emitWrite;
    int32_t value;
};

inline void lpmDebounceInit(LpmDebounceState *st) {
    if (st == nullptr) return;
    st->lastObserved  = -1;
    st->lastCommitted = -1;
}

inline LpmDebounceDecision lpmDebounceObserve(LpmDebounceState *st, bool lowPowerModeEnabled) {
    LpmDebounceDecision d = {};
    d.value     = lowPowerModeEnabled ? kLpmOn : kLpmOff;
    d.emitWrite = false;
    if (st == nullptr) return d;
    st->lastObserved = d.value;
    if (st->lastCommitted == d.value) return d;
    d.emitWrite = true;
    return d;
}

inline void lpmDebounceMarkCommitted(LpmDebounceState *st, int32_t value) {
    if (st == nullptr) return;
    if (!lpmValueIsValid(value)) return;
    st->lastCommitted = value;
    st->lastObserved  = value;
}

} // namespace opd2515_lpm_bridge

#endif // OPD2515_LPM_BRIDGE_H
