// SPDX-License-Identifier: BSD-2-Clause-Patent
// opd-lpmd — Root LaunchDaemon: macOS Low Power Mode -> kern.opd2515.lpm
//
// Four-section layout matching OnePlus erhai-thermald.m:
//   1. sysctl write helper
//   2. debounce state machine (shared Opd2515LpmBridge.h)
//   3. NSProcessInfoPowerStateDidChangeNotification callback
//   4. main: startup sync + NSRunLoop (zero poll, zero timer)
#import <Foundation/Foundation.h>
#include <cerrno>
#include <cstdio>
#include <sys/sysctl.h>
#include "Opd2515LpmBridge.h"

using namespace opd2515_lpm_bridge;

namespace {

LpmDebounceState gDebounce = {};

// ---------------------------------------------------------------------------
// 1. sysctl helper
// ---------------------------------------------------------------------------
bool writeLpmSysctl(int32_t value) {
    if (!lpmValueIsValid(value)) return false;
    int v = static_cast<int>(value);
    if (sysctlbyname(kLpmSysctlName, nullptr, nullptr, &v, sizeof(v)) != 0) {
        std::fprintf(stderr, "opd-lpmd: sysctlbyname %s=%d failed errno=%d\n",
                     kLpmSysctlName, v, errno);
        return false;
    }
    std::fprintf(stderr, "opd-lpmd: wrote %s=%d\n", kLpmSysctlName, v);
    return true;
}

void applyObservedLpm(bool enabled) {
    const LpmDebounceDecision d = lpmDebounceObserve(&gDebounce, enabled);
    if (!d.emitWrite) return;
    if (writeLpmSysctl(d.value)) {
        lpmDebounceMarkCommitted(&gDebounce, d.value);
    }
}

// ---------------------------------------------------------------------------
// 2. debounce + 3. NSProcessInfoPowerStateDidChangeNotification
// ---------------------------------------------------------------------------
void onPowerStateDidChange(NSNotification *note) {
    (void)note;
    applyObservedLpm(NSProcessInfo.processInfo.lowPowerModeEnabled);
}

} // namespace

// ---------------------------------------------------------------------------
// 4. main: startup sync + NSRunLoop (zero poll, zero timer)
// ---------------------------------------------------------------------------
int main(int argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        lpmDebounceInit(&gDebounce);
        NSOperationQueue *queue = [NSOperationQueue mainQueue];
        [[NSNotificationCenter defaultCenter]
            addObserverForName:NSProcessInfoPowerStateDidChangeNotification
                        object:nil
                         queue:queue
                    usingBlock:^(NSNotification *note) {
                        onPowerStateDidChange(note);
                    }];
        applyObservedLpm(NSProcessInfo.processInfo.lowPowerModeEnabled);
        [[NSRunLoop mainRunLoop] run];
    }
    return 0;
}
