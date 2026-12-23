// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): B5 Deep Sleep (LPM) Read-Only Telemetry & Sleep-Hint Driver.
//
// Zero MMIO reads/writes at boot.
//   - `lpm stats`: strictly read-only ISV=1 dump of rpmh-stats-v4 (0x0c3f0000).
//   - `lpm idle`:  prints PSCI OSI extended counters (cl5/ss3 denied, c4 fallback, cluster masks).
//   - `lpm sleepstats`: SMEM sleep_stats (item 605/606/…/631) per subsystem; command-path only.
#include "Opd2515Lpm.h"
#include "Opd2515LpmProto.h"

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <kern/thread_call.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include "qcom/QcomSmem.h"
}

extern "C" {
void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
void sm8845_usbcon_register_cmd(int (*fn)(const char *line));
uint32_t opd2515_psci_idle_get_mode(void);
void opd2515_psci_idle_get_stats(uint64_t *wfi_cnt, uint64_t *c4_cnt, uint64_t *cl5_cnt, uint64_t *ss3_cnt,
                                 uint64_t *wfi_ns, uint64_t *c4_ns, uint64_t *cl5_ns, uint64_t *ss3_ns,
                                 uint64_t *fails, uint64_t *ui_skips, int32_t *last_err, uint32_t *osi);
}

using namespace opd2515_lpm;

namespace {

enum LpmCmdMask : uint32_t {
    kCmdStats      = 1u << 0,
    kCmdIdle       = 1u << 1,
    kCmdRaw        = 1u << 2,
    kCmdSleepStats = 1u << 3,
};

struct LpmState {
    bool              inited;
    thread_call_t     workCall;
    volatile uint32_t pending;
    volatile uint32_t sleeping;
};

static LpmState gLpm = {};

struct SleepStatsSnap {
    bool           valid;
    uint8_t        present[kSmemSleepStatsSlotCount];
    SmemSleepStats rec[kSmemSleepStatsSlotCount];
    uint64_t       cl5Enter;
    uint64_t       cl5Try;
};
static SleepStatsSnap gSleepSnap = {};

__attribute__((noinline))
uint32_t lpmRd32(volatile uint8_t *base, uint32_t off) {
    uint32_t val;
    volatile uint32_t *addr = reinterpret_cast<volatile uint32_t *>(base + off);
    __asm__ volatile("ldr %w0, [%1]" : "=r"(val) : "r"(addr) : "memory");
    return val;
}

__attribute__((noinline))
void dumpIdle() {
    uint64_t wfiC = 0, c4C = 0, cl5C = 0, ss3C = 0;
    uint64_t wfiNs = 0, c4Ns = 0, cl5Ns = 0, ss3Ns = 0, fails = 0, uiSk = 0;
    uint64_t cl5Den = 0, ss3Den = 0, c4Fb = 0;
    uint32_t osi = 0, idleM = 0, cl0M = 0, cl1M = 0;
    int32_t lastErr = 0;
    opd2515_psci_idle_get_stats(&wfiC, &c4C, &cl5C, &ss3C, &wfiNs, &c4Ns, &cl5Ns, &ss3Ns,
                                &fails, &uiSk, &lastErr, &osi);
    opd2515_psci_idle_get_ext(&cl5Den, &ss3Den, &c4Fb, &idleM, &cl0M, &cl1M);
    uint64_t cl5Enter = 0, cl5Try = 0, cl5DenObs = 0, cl5Fb = 0, cl5ResNs = 0, cl5Down = 0;
    opd2515_psci_idle_get_cl5_obs(&cl5Enter, &cl5Try, &cl5DenObs, &cl5Fb, &cl5ResNs, &cl5Down);
    const uint64_t tot = wfiNs + c4Ns + cl5Ns + ss3Ns;
    sm8845_usbcon_printf(
        "\r\n[lpm] idle: mode=%u osi=%u sleeping=%u masks(idle=0x%02x cl0=0x%02x cl1=0x%02x)\r\n"
        "[lpm] cnts: wfi=%llu(%u%%) c4=%llu(%u%%) cl5=%llu(%u%%) ss3=%llu(%u%%)\r\n"
        "[lpm] cl5: enter=%llu try=%llu abort_den=%llu c4_fb=%llu res_ms=%llu mode_down=%llu min_res_us=%u\r\n"
        "[lpm] race: cl5_den=%llu ss3_den=%llu c4_fb=%llu ui_skip=%llu fail=%llu err=%d\r\n",
        opd2515_psci_idle_get_mode(), osi, __atomic_load_n(&gLpm.sleeping, __ATOMIC_ACQUIRE),
        idleM, cl0M, cl1M,
        (unsigned long long)wfiC, tot ? static_cast<uint32_t>((wfiNs * 100ULL) / tot) : 0u,
        (unsigned long long)c4C,  tot ? static_cast<uint32_t>((c4Ns  * 100ULL) / tot) : 0u,
        (unsigned long long)cl5C, tot ? static_cast<uint32_t>((cl5Ns * 100ULL) / tot) : 0u,
        (unsigned long long)ss3C, tot ? static_cast<uint32_t>((ss3Ns * 100ULL) / tot) : 0u,
        (unsigned long long)cl5Enter, (unsigned long long)cl5Try,
        (unsigned long long)cl5DenObs, (unsigned long long)cl5Fb,
        (unsigned long long)(cl5ResNs / 1000000ULL), (unsigned long long)cl5Down, kResCl5Us,
        (unsigned long long)cl5Den, (unsigned long long)ss3Den, (unsigned long long)c4Fb,
        (unsigned long long)uiSk, (unsigned long long)fails, lastErr);
}

__attribute__((noinline))
void dumpRpmhStats(bool raw) {
    IODeviceMemory *mem = IODeviceMemory::withRange(kRpmhStatsPhys, kRpmhStatsSize);
    if (!mem) { sm8845_usbcon_printf("\r\n[lpm] rpmh-stats: IODeviceMemory failed\r\n"); return; }
    IOMemoryMap *map = mem->map(static_cast<IOOptionBits>(kIOMapReadOnly) | static_cast<IOOptionBits>(kIOMapInhibitCache));
    mem->release();
    if (!map) { sm8845_usbcon_printf("\r\n[lpm] rpmh-stats: map failed\r\n"); return; }
    volatile uint8_t *va = reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress());

    if (raw) {
        sm8845_usbcon_printf("\r\n[lpm] rpmh-stats@0x%llx raw (0x000..0x200):\r\n",
                             static_cast<unsigned long long>(kRpmhStatsPhys));
        for (uint32_t off = 0u; off < 0x200u; off += 16u) {
            sm8845_usbcon_printf("  +0x%03x: %08x %08x %08x %08x\r\n", off,
                                 lpmRd32(va, off), lpmRd32(va, off + 4u),
                                 lpmRd32(va, off + 8u), lpmRd32(va, off + 12u));
        }
    } else {
        // Verified live on SM8845P (OPD2515) Boot #198:
        //   +0x000..+0x008: section header offsets (0x040 AOSS hdr, 0x048 stats base, 0x0a8 end)
        //   +0x048: 'aosd', +0x068: 'cxsd', +0x088: 'ddr ' (stride 0x20: 4cc, cnt, enter64, exit64, accum64)
        //   +0x100: live ddr_stats entries (stride 0x10: [mhz<<16|type], cnt, accum_lo, accum_hi)
        sm8845_usbcon_printf("\r\n[lpm] rpmh-stats@0x%llx (aoss=0x%08x):\r\n",
                             static_cast<unsigned long long>(kRpmhStatsPhys), lpmRd32(va, 0x040u));
        for (uint32_t off = 0x048u; off < 0x0a8u; off += 0x20u) {
            const uint32_t st  = lpmRd32(va, off + 0x00u);
            if (!isPrintable4cc(st)) continue;
            const uint32_t cnt = lpmRd32(va, off + 0x04u);
            const uint64_t acc = static_cast<uint64_t>(lpmRd32(va, off + 0x18u)) |
                                 (static_cast<uint64_t>(lpmRd32(va, off + 0x1cu)) << 32);
            char tag[5] = {
                static_cast<char>((st >> 0) & 0xffu), static_cast<char>((st >> 8) & 0xffu),
                static_cast<char>((st >> 16) & 0xffu), static_cast<char>((st >> 24) & 0xffu), '\0',
            };
            sm8845_usbcon_printf("  stat '%s': cnt=%u accum=%llums\r\n",
                                 tag, cnt, static_cast<unsigned long long>(qtimerTicksToMs(acc)));
        }
        sm8845_usbcon_printf("[lpm] ddr_stats (+0x100):\r\n");
        for (uint32_t off = 0x100u; off < 0x200u; off += 0x10u) {
            const uint32_t w0  = lpmRd32(va, off + 0x00u);
            const uint32_t cnt = lpmRd32(va, off + 0x04u);
            if (w0 == 0u && cnt == 0u) continue;
            const uint32_t mhz = w0 >> 16;
            const uint64_t acc = static_cast<uint64_t>(lpmRd32(va, off + 0x08u)) |
                                 (static_cast<uint64_t>(lpmRd32(va, off + 0x0cu)) << 32);
            sm8845_usbcon_printf("  %4u MHz (0x%04x): cnt=%u accum=%llums\r\n",
                                 mhz, w0 & 0xffffu, cnt, static_cast<unsigned long long>(qtimerTicksToMs(acc)));
        }
    }
    map->release();
}

static uint64_t readQtimerTicks() {
    uint64_t v = 0ULL;
#if defined(__aarch64__)
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
#endif
    return v;
}

static bool findSleepStatsItem(const QcomSmem *smem, const SmemSleepStatsSlot &slot,
                               uint32_t *off, uint32_t *sz) {
    QcomSmemPartition part = {};
    if (slot.global) {
        if (qcom_smem_partition(smem, QCOM_SMEM_HOST_GLOBAL, QCOM_SMEM_HOST_GLOBAL, &part) == QcomSmemOk &&
            qcom_smem_find(smem, &part, slot.item, off, sz) == QcomSmemOk && *sz >= kSmemSleepStatsBytes) {
            return true;
        }
    }
    if (qcom_smem_partition(smem, QCOM_SMEM_HOST_APPS, slot.pid, &part) == QcomSmemOk &&
        qcom_smem_find(smem, &part, slot.item, off, sz) == QcomSmemOk && *sz >= kSmemSleepStatsBytes) {
        return true;
    }
    if (!slot.global &&
        qcom_smem_partition(smem, QCOM_SMEM_HOST_GLOBAL, QCOM_SMEM_HOST_GLOBAL, &part) == QcomSmemOk &&
        qcom_smem_find(smem, &part, slot.item, off, sz) == QcomSmemOk && *sz >= kSmemSleepStatsBytes) {
        return true;
    }
    return false;
}

static void copySleepStatsRaw(volatile uint8_t *va, uint32_t off, uint8_t raw[kSmemSleepStatsBytes]) {
    for (uint32_t i = 0u; i < kSmemSleepStatsBytes; i += 4u) {
        const uint32_t w = lpmRd32(va, off + i);
        raw[i + 0u] = static_cast<uint8_t>(w);
        raw[i + 1u] = static_cast<uint8_t>(w >> 8);
        raw[i + 2u] = static_cast<uint8_t>(w >> 16);
        raw[i + 3u] = static_cast<uint8_t>(w >> 24);
    }
}

// Command-path only. Never called from PSCI idle / CL5 hot path.
__attribute__((noinline))
void dumpSleepStats() {
    IODeviceMemory *mem = IODeviceMemory::withRange(kSmemPhys, kSmemSize);
    if (!mem) { sm8845_usbcon_printf("\r\n[lpm] sleepstats: IODeviceMemory failed\r\n"); return; }
    IOMemoryMap *map = mem->map(static_cast<IOOptionBits>(kIOMapReadOnly) | static_cast<IOOptionBits>(kIOMapInhibitCache));
    mem->release();
    if (!map) { sm8845_usbcon_printf("\r\n[lpm] sleepstats: map failed\r\n"); return; }
    volatile uint8_t *va = reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress());
    QcomSmem smem = { va, kSmemSize };

    SleepStatsSnap cur = {};
    uint64_t cl5DenObs = 0, cl5Fb = 0, cl5ResNs = 0, cl5Down = 0;
    opd2515_psci_idle_get_cl5_obs(&cur.cl5Enter, &cur.cl5Try, &cl5DenObs, &cl5Fb, &cl5ResNs, &cl5Down);
    (void)cl5DenObs; (void)cl5Fb; (void)cl5ResNs; (void)cl5Down;

    const uint64_t nowTicks = readQtimerTicks();
    sm8845_usbcon_printf(
        "\r\n[lpm] sleepstats smem@0x%llx item/pid table (SM8xxx generic; missing=absent on this SoC)\r\n",
        static_cast<unsigned long long>(kSmemPhys));

    for (uint32_t i = 0u; i < kSmemSleepStatsSlotCount; ++i) {
        const SmemSleepStatsSlot &slot = kSmemSleepStatsSlots[i];
        uint32_t off = 0u, sz = 0u;
        if (!findSleepStatsItem(&smem, slot, &off, &sz)) {
            sm8845_usbcon_printf("  %-12s item=%u pid=%u%s present=0\r\n",
                                 slot.name, slot.item, slot.pid, slot.global ? "(global)" : "");
            continue;
        }
        uint8_t raw[kSmemSleepStatsBytes] = {};
        copySleepStatsRaw(va, off, raw);
        SmemSleepStats rec = {};
        if (!smemSleepStatsDecode(raw, kSmemSleepStatsBytes, &rec)) {
            sm8845_usbcon_printf("  %-12s item=%u pid=%u%s present=1 decode=FAIL sz=%u\r\n",
                                 slot.name, slot.item, slot.pid, slot.global ? "(global)" : "", sz);
            continue;
        }
        cur.present[i] = 1u;
        cur.rec[i] = rec;
        const uint64_t accAdj = smemSleepStatsAccumAdjusted(rec, nowTicks);
        const uint64_t lastDur = smemSleepStatsLastDurTicks(rec);
        const uint32_t inSleep = smemSleepStatsInSleep(rec) ? 1u : 0u;
        char tag[5] = {};
        if (isPrintable4cc(rec.version)) {
            tag[0] = static_cast<char>(rec.version & 0xffu);
            tag[1] = static_cast<char>((rec.version >> 8) & 0xffu);
            tag[2] = static_cast<char>((rec.version >> 16) & 0xffu);
            tag[3] = static_cast<char>((rec.version >> 24) & 0xffu);
        }
        sm8845_usbcon_printf(
            "  %-12s item=%u pid=%u%s present=1 ver=0x%x%s%s count=%u last_in=%llums last_out=%llums "
            "accum=%llums last_dur=%llums in_sleep=%u\r\n",
            slot.name, slot.item, slot.pid, slot.global ? "(global)" : "", rec.version,
            tag[0] ? " tag=" : "", tag[0] ? tag : "",
            rec.count,
            static_cast<unsigned long long>(qtimerTicksToMs(rec.lastEnteredAt)),
            static_cast<unsigned long long>(qtimerTicksToMs(rec.lastExitedAt)),
            static_cast<unsigned long long>(qtimerTicksToMs(accAdj)),
            static_cast<unsigned long long>(qtimerTicksToMs(lastDur)),
            inSleep);
    }

    if (!gSleepSnap.valid) {
        sm8845_usbcon_printf(
            "[lpm] sleepstats delta: no previous snapshot (re-run `lpm sleepstats` after idle/CL5)\r\n"
            "[lpm] sleepstats cl5: enter=%llu try=%llu (hook is command-path only; idle path does not read SMEM)\r\n",
            static_cast<unsigned long long>(cur.cl5Enter),
            static_cast<unsigned long long>(cur.cl5Try));
    } else {
        const SmemSleepStatsDelta apss = (cur.present[kSmemSleepStatsApssIndex] &&
                                          gSleepSnap.present[kSmemSleepStatsApssIndex])
            ? smemSleepStatsDiff(gSleepSnap.rec[kSmemSleepStatsApssIndex],
                                 cur.rec[kSmemSleepStatsApssIndex])
            : SmemSleepStatsDelta{};
        const uint64_t cl5EnterD = (cur.cl5Enter >= gSleepSnap.cl5Enter)
                                       ? (cur.cl5Enter - gSleepSnap.cl5Enter) : 0ULL;
        const uint64_t cl5TryD = (cur.cl5Try >= gSleepSnap.cl5Try)
                                     ? (cur.cl5Try - gSleepSnap.cl5Try) : 0ULL;
        const char *hint = "no apss sleep_stats movement";
        if (apss.advanced) hint = "apss sleep_stats advanced";
        else if (cl5EnterD > 0ULL) hint = "cl5 entered but apss sleep_stats did not advance";
        sm8845_usbcon_printf(
            "[lpm] sleepstats delta: apss count_d=%d accum_d=%llums advanced=%u in_sleep=%u | "
            "cl5 enter_d=%llu try_d=%llu -> %s\r\n",
            apss.countDelta,
            static_cast<unsigned long long>(qtimerTicksToMs(apss.accumDelta)),
            apss.advanced, apss.inSleep,
            static_cast<unsigned long long>(cl5EnterD),
            static_cast<unsigned long long>(cl5TryD),
            hint);
    }
    cur.valid = true;
    gSleepSnap = cur;
    map->release();
}

void onWork(thread_call_param_t, thread_call_param_t) {
    for (;;) {
        const uint32_t m = __atomic_exchange_n(&gLpm.pending, 0u, __ATOMIC_ACQ_REL);
        if (m == 0u) break;
        if (m & kCmdIdle)       dumpIdle();
        if (m & kCmdStats)      dumpRpmhStats(false);
        if (m & kCmdRaw)        dumpRpmhStats(true);
        if (m & kCmdSleepStats) dumpSleepStats();
    }
}

void queueCmd(uint32_t bits) {
    __atomic_fetch_or(&gLpm.pending, bits, __ATOMIC_ACQ_REL);
    if (gLpm.workCall) thread_call_enter(gLpm.workCall);
}

int cmdLpm(const char *line) {
    if (!line || strncmp(line, "lpm", 3) != 0) return 0;
    const char *arg = line + 3;
    if (*arg != '\0' && *arg != ' ') return 0;
    while (*arg == ' ') ++arg;
    if (*arg == '\0' || strcmp(arg, "idle") == 0) queueCmd(kCmdIdle);
    else if (strcmp(arg, "stats") == 0)           queueCmd(kCmdStats);
    else if (strcmp(arg, "raw") == 0)             queueCmd(kCmdRaw);
    else if (strcmp(arg, "sleepstats") == 0 || strcmp(arg, "ss") == 0)
                                                  queueCmd(kCmdSleepStats);
    else if (strcmp(arg, "all") == 0)             queueCmd(kCmdIdle | kCmdStats | kCmdSleepStats);
    else {
        sm8845_usbcon_printf("\r\n[lpm] usage: lpm <idle|stats|sleepstats|raw|all>\r\n");
    }
    return 1;
}

} // namespace

extern "C" void opd2515_lpm_init(void) {
    if (gLpm.inited) return;
    gLpm.inited   = true;
    gLpm.workCall = thread_call_allocate(onWork, nullptr);
    if (!gLpm.workCall) return;
    sm8845_usbcon_register_cmd(cmdLpm);
}

extern "C" void opd2515_lpm_set_sleeping(int sleeping) {
    __atomic_store_n(&gLpm.sleeping, sleeping ? 1u : 0u, __ATOMIC_RELEASE);
}

extern "C" int opd2515_lpm_is_sleeping(void) {
    return __atomic_load_n(&gLpm.sleeping, __ATOMIC_ACQUIRE) ? 1 : 0;
}
