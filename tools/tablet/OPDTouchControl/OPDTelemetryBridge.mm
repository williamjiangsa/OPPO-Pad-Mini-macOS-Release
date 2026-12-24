// SPDX-License-Identifier: BSD-2-Clause-Patent
// ObjC++ telemetry bridge implementation for OPDTouchControl.

#import "OPDTelemetryBridge.h"
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include "Opd2515TelemetryProto.h"

#include <ifaddrs.h>
#include <mach/mach.h>
#include <mach/processor_info.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>

@implementation OPDSubsysKv @end
@implementation OPDSubsysEntry @end
@implementation OPDCpuOppDomain @end
@implementation OPDCoreTelemetrySample
- (instancetype)init {
    self = [super init];
    if (self) {
        _cpuOpp = @[];
        _cpuOppHistAvailable = NO;
    }
    return self;
}
@end
@implementation OPDTelemetryHistoryPoint @end

// v1 core telemetry ended at the health ledger (296 B). v2 appends the OPP
// histogram; future versions may grow further — we only copy the prefix we know.
static constexpr size_t kCoreTelemV1Bytes =
    offsetof(Opd2515CoreTelemetryV1, cpuLevelCount);
static constexpr size_t kCoreTelemV2Bytes =
    offsetof(Opd2515CoreTelemetryV1, cpuResidencyMs) +
    sizeof(((Opd2515CoreTelemetryV1 *)0)->cpuResidencyMs);
static constexpr size_t kSysctlBlobCap = 256u * 1024u;
static_assert(kCoreTelemV1Bytes == 296, "v1 core telemetry prefix is 296 bytes");
static_assert(kCoreTelemV2Bytes == 1072, "v2 core telemetry size is 1072 bytes");

static void *readSysctlBlob(const char *name, size_t minBytes, size_t fallbackBytes, size_t *outLen) {
    size_t need = 0;
    if (sysctlbyname(name, nullptr, &need, nullptr, 0) != 0 || need < minBytes) {
        need = fallbackBytes;
    }
    if (need < minBytes) return nullptr;
    if (need > kSysctlBlobCap) need = kSysctlBlobCap;
    void *buf = calloc(1, need);
    if (!buf) return nullptr;
    size_t got = need;
    if (sysctlbyname(name, buf, &got, nullptr, 0) != 0 || got < minBytes) {
        free(buf);
        return nullptr;
    }
    if (outLen) *outLen = got;
    return buf;
}

static bool parseCoreTelemetryPrefix(const void *buf, size_t got, Opd2515CoreTelemetryV1 *out) {
    if (!buf || !out || got < kCoreTelemV1Bytes) return false;
    memset(out, 0, sizeof(*out));
    const auto *hdr = static_cast<const uint32_t *>(buf);
    const uint32_t abi = hdr[0];
    const uint32_t declared = hdr[1];
    if (abi < 1u) return false;
    if (declared != 0u && declared < kCoreTelemV1Bytes) return false;
    size_t take = got;
    if (declared >= kCoreTelemV1Bytes && declared < take) take = declared;
    if (take > sizeof(*out)) take = sizeof(*out);
    memcpy(out, buf, take);
    return true;
}

static NSArray<OPDCpuOppDomain *> *cpuOppArrayFromRaw(const Opd2515CoreTelemetryV1 *raw) {
    NSMutableArray<OPDCpuOppDomain *> *opp = [NSMutableArray arrayWithCapacity:OPD_CPU_OPP_DOMAINS];
    for (uint32_t d = 0; d < OPD_CPU_OPP_DOMAINS; ++d) {
        uint32_t n = raw->cpuLevelCount[d];
        if (n > OPD_CPU_OPP_LEVELS) n = OPD_CPU_OPP_LEVELS;
        NSMutableArray<NSNumber *> *khz = [NSMutableArray arrayWithCapacity:n];
        NSMutableArray<NSNumber *> *ms = [NSMutableArray arrayWithCapacity:n];
        for (uint32_t i = 0; i < n; ++i) {
            [khz addObject:@(raw->cpuLevelKhz[d][i])];
            [ms addObject:@(raw->cpuResidencyMs[d][i])];
        }
        OPDCpuOppDomain *row = [[OPDCpuOppDomain alloc] init];
        row.domain = d;
        row.curLevelIdx = raw->cpuCurLevelIdx[d];
        row.levelsKhz = khz;
        row.residencyMs = ms;
        [opp addObject:row];
    }
    return opp;
}

static NSArray<NSDictionary *> *cpuOppJsonArray(NSArray<OPDCpuOppDomain *> *opp) {
    NSMutableArray<NSDictionary *> *out = [NSMutableArray arrayWithCapacity:opp.count];
    for (OPDCpuOppDomain *d in opp) {
        [out addObject:@{
            @"domain": @(d.domain),
            @"curLevelIdx": @(d.curLevelIdx),
            @"levelsKhz": d.levelsKhz ?: @[],
            @"residencyMs": d.residencyMs ?: @[]
        }];
    }
    return out;
}

static constexpr NSUInteger kMaxHistoryPoints = 900; // 15 min @ 1 Hz (~86 KiB)

static const char *const kTsensNames[49] = {
    "cpullc-0-0", "cpullc-0-1", "qmx-0-0", "qmx-0-1", "qmx-0-2",
    "cpu-0-0-0", "cpu-0-0-1", "cpu-0-1-0", "cpu-0-1-1", "cpu-0-2-0", "cpu-0-2-1",
    "cpu-0-3-0", "cpu-0-3-1", "cpu-0-4-0", "cpu-0-4-1", "cpu-0-5-0", "cpu-0-5-1",
    "cpullc-1-0", "cpullc-1-1", "qmx-1-0", "qmx-1-1", "qmx-1-2", "qmx-1-3", "qmx-1-4",
    "cpu-1-0-0", "cpu-1-0-1", "cpu-1-1-0", "cpu-1-1-1",
    "nsphvx-0", "nsphvx-1", "nsphvx-2", "nsphmx-0", "nsphmx-1",
    "gpuss-0", "gpuss-1", "gpuss-2", "gpuss-3", "gpuss-4", "gpuss-5", "gpuss-6", "gpuss-7",
    "ddr", "mdmss-0", "mdmss-1", "mdmss-2", "mdmss-3", "camera-0", "camera-1", "video"
};

@interface OPDTelemetryBridge () {
    NSTimer *_timer;
    NSTimeInterval _requestedInterval;
    BOOL _requestedIncludeSubsys;
    BOOL _pausedForSleep;

    NSMutableArray<OPDTelemetryHistoryPoint *> *_history;
    OPDCoreTelemetrySample *_latestSample;
    NSArray<OPDSubsysEntry *> *_latestSubsystems;

    processor_info_array_t _prevCpuInfo;
    mach_msg_type_number_t _prevCpuInfoCnt;
    natural_t _prevCpuCount;

    uint64_t _prevRxBytes;
    uint64_t _prevTxBytes;
    double _prevNetTs;
    BOOL _hasPrevNet;

    double _lastSampleTs;
    double _lastIpsCheckTs;
    BOOL _ipsScanInFlight;
    NSInteger _cachedNewIps;
    NSInteger _cachedTotalIps;
    NSArray<NSString *> *_cachedNewIpsNames;
}
@end

@implementation OPDTelemetryBridge

@synthesize latestSample = _latestSample;
@synthesize latestSubsystems = _latestSubsystems;

- (instancetype)init {
    self = [super init];
    if (self) {
        _history = [NSMutableArray arrayWithCapacity:kMaxHistoryPoints];
        _latestSubsystems = @[];
        _cachedNewIpsNames = @[];

        NSNotificationCenter *wc = [[NSWorkspace sharedWorkspace] notificationCenter];
        [wc addObserver:self selector:@selector(onSleepOrResign:) name:NSWorkspaceScreensDidSleepNotification object:nil];
        [wc addObserver:self selector:@selector(onSleepOrResign:) name:NSWorkspaceSessionDidResignActiveNotification object:nil];
        [wc addObserver:self selector:@selector(onWakeOrActive:) name:NSWorkspaceScreensDidWakeNotification object:nil];
        [wc addObserver:self selector:@selector(onWakeOrActive:) name:NSWorkspaceSessionDidBecomeActiveNotification object:nil];
    }
    return self;
}

- (void)dealloc {
    [_timer invalidate];
    _timer = nil;
    [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:self];
    if (_prevCpuInfo) {
        vm_deallocate(mach_task_self(), (vm_address_t)_prevCpuInfo, sizeof(integer_t) * _prevCpuInfoCnt);
        _prevCpuInfo = NULL;
    }
}

- (BOOL)isPolling {
    return _timer != nil && _timer.isValid;
}

- (void)onSleepOrResign:(NSNotification *)note {
    (void)note;
    if (_requestedInterval > 0) {
        _pausedForSleep = YES;
        [_timer invalidate];
        _timer = nil;
    }
}

- (void)onWakeOrActive:(NSNotification *)note {
    (void)note;
    if (_pausedForSleep && _requestedInterval > 0) {
        _pausedForSleep = NO;
        [self armTimer];
    }
}

- (void)armTimer {
    [_timer invalidate];
    _timer = nil;
    if (_requestedInterval <= 0 || _pausedForSleep) return;
    __weak __typeof__(self) weakSelf = self;
    _timer = [NSTimer scheduledTimerWithTimeInterval:_requestedInterval repeats:YES block:^(NSTimer * _Nonnull t) {
        (void)t;
        __strong __typeof__(self) s = weakSelf;
        if (s) [s sampleNowIncludeSubsystems:s->_requestedIncludeSubsys];
    }];
    _timer.tolerance = MIN(_requestedInterval * 0.2, 0.5);
}

- (void)startPollingWithInterval:(NSTimeInterval)interval includeSubsystems:(BOOL)includeSubsystems {
    if (interval < 0.25) interval = 0.25;
    _requestedInterval = interval;
    _requestedIncludeSubsys = includeSubsystems;
    [self armTimer];
    if (!_latestSample) {
        [self sampleNowIncludeSubsystems:includeSubsystems];
    } else if ((CACurrentMediaTime() - _lastSampleTs) >= 0.9 || (includeSubsystems && _latestSubsystems.count == 0)) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(self) s = weakSelf;
            if (s && s->_requestedInterval > 0) {
                [s sampleNowIncludeSubsystems:s->_requestedIncludeSubsys];
            }
        });
    }
}

- (void)stopPolling {
    _requestedInterval = 0;
    _pausedForSleep = NO;
    [_timer invalidate];
    _timer = nil;
}

- (NSArray<NSNumber *> *)sampleCpuUsageWithTotal:(double *)outTotal {
    natural_t numCpus = 0;
    processor_info_array_t cpuInfo = NULL;
    mach_msg_type_number_t numCpuInfo = 0;
    kern_return_t kr = host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &numCpus, &cpuInfo, &numCpuInfo);
    if (kr != KERN_SUCCESS || !cpuInfo) {
        if (outTotal) *outTotal = 0.0;
        return @[];
    }
    NSMutableArray<NSNumber *> *arr = [NSMutableArray arrayWithCapacity:numCpus];
    double sumInUse = 0.0, sumTotal = 0.0;
    for (natural_t i = 0; i < numCpus; ++i) {
        integer_t user = cpuInfo[CPU_STATE_MAX * i + CPU_STATE_USER];
        integer_t sys  = cpuInfo[CPU_STATE_MAX * i + CPU_STATE_SYSTEM];
        integer_t nice = cpuInfo[CPU_STATE_MAX * i + CPU_STATE_NICE];
        integer_t idle = cpuInfo[CPU_STATE_MAX * i + CPU_STATE_IDLE];
        double inUse = (double)(user + sys + nice);
        double total = inUse + (double)idle;
        if (_prevCpuInfo && i < _prevCpuCount) {
            integer_t pu = _prevCpuInfo[CPU_STATE_MAX * i + CPU_STATE_USER];
            integer_t ps = _prevCpuInfo[CPU_STATE_MAX * i + CPU_STATE_SYSTEM];
            integer_t pn = _prevCpuInfo[CPU_STATE_MAX * i + CPU_STATE_NICE];
            integer_t pi = _prevCpuInfo[CPU_STATE_MAX * i + CPU_STATE_IDLE];
            inUse = (double)((user - pu) + (sys - ps) + (nice - pn));
            total = inUse + (double)(idle - pi);
        }
        double frac = (total > 0.0 && inUse >= 0.0) ? MIN(MAX(inUse / total, 0.0), 1.0) : 0.0;
        [arr addObject:@(frac)];
        sumInUse += MAX(inUse, 0.0);
        sumTotal += MAX(total, 0.0);
    }
    if (_prevCpuInfo) {
        vm_deallocate(mach_task_self(), (vm_address_t)_prevCpuInfo, sizeof(integer_t) * _prevCpuInfoCnt);
    }
    _prevCpuInfo = cpuInfo;
    _prevCpuInfoCnt = numCpuInfo;
    _prevCpuCount = numCpus;
    if (outTotal) *outTotal = (sumTotal > 0.0) ? MIN(MAX(sumInUse / sumTotal, 0.0), 1.0) : 0.0;
    return arr;
}

- (void)sampleNetEn0Rx:(double *)outRx tx:(double *)outTx {
    double now = CACurrentMediaTime();
    uint64_t rx = 0, tx = 0;
    BOOL found = NO;
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) == 0 && ifap) {
        for (struct ifaddrs *p = ifap; p; p = p->ifa_next) {
            if (!p->ifa_name || !p->ifa_data || !p->ifa_addr) continue;
            if (p->ifa_addr->sa_family != AF_LINK) continue;
            if (strcmp(p->ifa_name, "en0") == 0) {
                const struct if_data *ifd = (const struct if_data *)p->ifa_data;
                rx = ifd->ifi_ibytes;
                tx = ifd->ifi_obytes;
                found = YES;
                break;
            }
        }
        freeifaddrs(ifap);
    }
    double rxBps = 0.0, txBps = 0.0;
    if (found && _hasPrevNet && now > _prevNetTs + 0.05) {
        double dt = now - _prevNetTs;
        if (rx >= _prevRxBytes) rxBps = (double)(rx - _prevRxBytes) / dt;
        if (tx >= _prevTxBytes) txBps = (double)(tx - _prevTxBytes) / dt;
    }
    if (found) {
        _prevRxBytes = rx;
        _prevTxBytes = tx;
        _prevNetTs = now;
        _hasPrevNet = YES;
    }
    if (outRx) *outRx = rxBps;
    if (outTx) *outTx = txBps;
}

- (void)scanIpsWithUptimeMs:(uint64_t)uptimeMs
                   outTotal:(NSInteger *)outTotal
                     outNew:(NSInteger *)outNew
                   outNames:(NSArray<NSString *> * _Nonnull * _Nonnull)outNames {
    NSString *userDir = [@"~/Library/Logs/DiagnosticReports" stringByExpandingTildeInPath];
    NSArray<NSString *> *dirs = @[
        @"/Library/Logs/DiagnosticReports",
        userDir ?: @""
    ];
    NSDate *bootEst = [NSDate dateWithTimeIntervalSinceNow:-(double)uptimeMs / 1000.0];
    NSInteger total = 0, recent = 0;
    NSMutableArray<NSString *> *names = [NSMutableArray array];
    NSMutableSet<NSString *> *seenDirs = [NSMutableSet set];
    NSFileManager *fm = [NSFileManager defaultManager];
    for (NSString *dir in dirs) {
        if (dir.length == 0 || [seenDirs containsObject:dir]) continue;
        [seenDirs addObject:dir];
        NSArray<NSString *> *items = [fm contentsOfDirectoryAtPath:dir error:nil];
        for (NSString *fn in items) {
            if (![fn hasSuffix:@".ips"]) continue;
            total++;
            NSString *full = [dir stringByAppendingPathComponent:fn];
            NSDictionary *attrs = [fm attributesOfItemAtPath:full error:nil];
            NSDate *mtime = attrs[NSFileModificationDate];
            if (mtime && [mtime compare:bootEst] != NSOrderedAscending) {
                recent++;
                [names addObject:fn];
            }
        }
    }
    if (outTotal) *outTotal = total;
    if (outNew) *outNew = recent;
    *outNames = [names copy];
}

- (void)refreshIpsCacheIfNeededWithUptimeMs:(uint64_t)uptimeMs force:(BOOL)force {
    double now = CACurrentMediaTime();
    if (force) {
        _lastIpsCheckTs = now;
        NSInteger total = 0, recent = 0;
        NSArray<NSString *> *names = @[];
        [self scanIpsWithUptimeMs:uptimeMs outTotal:&total outNew:&recent outNames:&names];
        _cachedTotalIps = total;
        _cachedNewIps = recent;
        _cachedNewIpsNames = names;
        return;
    }
    if (_ipsScanInFlight || (now - _lastIpsCheckTs) < 10.0) return;
    _lastIpsCheckTs = now;
    _ipsScanInFlight = YES;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        __strong __typeof__(self) strongSelf = weakSelf;
        if (!strongSelf) return;
        NSInteger total = 0, recent = 0;
        NSArray<NSString *> *names = @[];
        [strongSelf scanIpsWithUptimeMs:uptimeMs outTotal:&total outNew:&recent outNames:&names];
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(self) s = weakSelf;
            if (!s) return;
            s->_cachedTotalIps = total;
            s->_cachedNewIps = recent;
            s->_cachedNewIpsNames = names;
            s->_ipsScanInFlight = NO;
        });
    });
}

- (void)sampleNowIncludeSubsystems:(BOOL)includeSubsystems {
    OPDCoreTelemetrySample *s = [[OPDCoreTelemetrySample alloc] init];
    s.cpuOpp = @[];
    s.cpuOppHistAvailable = NO;
    Opd2515CoreTelemetryV1 raw = {};
    size_t blobLen = 0;
    void *blob = readSysctlBlob("kern.opd2515.telemetry", kCoreTelemV1Bytes,
                                sizeof(Opd2515CoreTelemetryV1), &blobLen);
    if (blob && parseCoreTelemetryPrefix(blob, blobLen, &raw)) {
        s.kernelAvailable = YES;
        s.uptimeMs = raw.uptimeMs;
        s.flags = raw.flags;
        s.cpuPerfMhz = raw.cpuPerfMhz;
        s.cpuPrimeMhz = raw.cpuPrimeMhz;
        s.freqGovOn = raw.freqGovOn != 0;
        s.thermalPressure = raw.thermalPressure;
        s.tsensHotIdx = raw.tsensHotIdx;
        s.tsensValidCount = raw.tsensValidCount;
        s.tsensMaxC = raw.tsensMaxDeciC / 10.0;
        NSMutableArray<NSNumber *> *ts = [NSMutableArray arrayWithCapacity:OPD_TSENS_SENSOR_COUNT];
        for (uint32_t i = 0; i < OPD_TSENS_SENSOR_COUNT; ++i) {
            [ts addObject:@(raw.tsensDeciC[i] / 10.0)];
        }
        s.tsensSensorsC = ts;
        s.idleMode = raw.idleMode;
        s.idleFailCnt = raw.idleFailCnt;
        s.wfiPct = raw.wfiPct;
        s.c4Pct = raw.c4Pct;
        s.cl5Pct = raw.cl5Pct;
        s.ss3Pct = raw.ss3Pct;

        s.gpuUp = raw.gpuUp != 0;
        s.gpuGxOn = raw.gpuGxOn != 0;
        s.gpuMhz = raw.gpuMhz;
        s.gpuOppIdx = raw.gpuOppIdx;
        s.gpuBusyPct = raw.gpuBusyPct;
        s.gpuDcvsOn = raw.gpuDcvsOn != 0;
        s.gpuIfpcOn = raw.gpuIfpcOn != 0;
        s.gpuIfpcPct = raw.gpuIfpcPct;
        s.gpuCb0Fsr = raw.gpuCb0Fsr;

        s.dpuDirectLive = raw.dpuDirectLive != 0;
        s.dpuRefreshHz = raw.dpuRefreshHz ? raw.dpuRefreshHz : 120;
        s.blPct = raw.blPct;
        s.alsAutoOn = raw.alsAutoOn != 0;
        s.alsLux = raw.alsLux;
        s.displayRotDeg = raw.displayRotDeg;
        s.intfFrame = raw.intfFrame;
        s.fbPerfActive = (raw.flags & OPD_TELEM_FLAG_FB_PERF) != 0;
        s.fbPerfFull = (raw.flags & OPD_TELEM_FLAG_FB_PERF_FULL) != 0;
        s.fps = raw.fpsX10 / 10.0;
        s.distinctFps = raw.distinctFpsX10 / 10.0;
        s.frameP50Ms = raw.frameP50Us / 1000.0;
        s.frameP99Ms = raw.frameP99Us / 1000.0;
        s.in2photonP95Ms = raw.in2photonP95Us / 1000.0;
        s.scanOvl = raw.scanOvl;
        s.dpuCb3Fsr = raw.dpuCb3Fsr;

        s.batValid = raw.batValid != 0;
        s.socPct = raw.socPct;
        s.dischg = raw.dischg != 0;
        s.usbOnline = raw.usbOnline != 0;
        s.chgSusp = raw.chgSusp != 0;
        s.chgLimitOn = raw.chgLimitOn != 0;
        s.chgLimitPct = raw.chgLimitPct ? raw.chgLimitPct : 80;
        s.chgLimitPaused = raw.chgLimitPaused != 0;
        s.vbatMv = raw.vbatMv;
        s.ibatMa = raw.ibatMa;
        s.powerMw = raw.powerMw;
        s.batTempC = raw.batCentiC / 100.0;
        s.vbusMv = raw.vbusMv;
        s.ibusMa = raw.ibusMa;

        s.accelX = raw.accelMmS2[0];
        s.accelY = raw.accelMmS2[1];
        s.accelZ = raw.accelMmS2[2];
        s.imuOrient = raw.imuOrient;
        s.hallClosed = raw.hallClosed != 0;
        s.hallEnable = raw.hallEnable != 0;
        s.rtcValid = raw.rtcValid != 0;

        s.smmuErrCount = raw.smmuErrCount;
        s.subsysCount = raw.subsysCount;
        s.subsysFaultMask = raw.subsysFaultMask;
        NSMutableArray<NSNumber *> *cbs = [NSMutableArray arrayWithCapacity:OPD_SMMU_LED_COUNT];
        for (uint32_t i = 0; i < OPD_SMMU_LED_COUNT; ++i) {
            [cbs addObject:@(raw.smmuCbFsr[i])];
        }
        s.smmuCbFsr = cbs;

        size_t usable = blobLen;
        if (raw.structSize >= kCoreTelemV1Bytes && (size_t)raw.structSize < usable) {
            usable = (size_t)raw.structSize;
        }
        const bool hasV2 = (usable >= kCoreTelemV2Bytes) &&
                           (raw.abiVersion >= 2u || raw.structSize >= kCoreTelemV2Bytes);
        if (hasV2) {
            s.cpuOppHistAvailable = YES;
            s.cpuOpp = cpuOppArrayFromRaw(&raw);
        }
        free(blob);
        blob = nullptr;
    } else {
        if (blob) {
            free(blob);
            blob = nullptr;
        }
        s.kernelAvailable = NO;
        s.dpuRefreshHz = 120;
        s.alsLux = -1;
        s.imuOrient = -1;
        s.tsensHotIdx = 0xFF;
        s.chgLimitPct = 80;
        s.tsensSensorsC = @[];
        s.smmuCbFsr = @[@(OPD_SMMU_FSR_UNAVAILABLE), @(OPD_SMMU_FSR_UNAVAILABLE), @(OPD_SMMU_FSR_UNAVAILABLE),
                        @(OPD_SMMU_FSR_UNAVAILABLE), @(OPD_SMMU_FSR_UNAVAILABLE), @(OPD_SMMU_FSR_UNAVAILABLE),
                        @(OPD_SMMU_FSR_UNAVAILABLE)];
    }

    double cpuTot = 0.0;
    s.cpuCoreUsage = [self sampleCpuUsageWithTotal:&cpuTot];
    s.cpuTotalUsage = cpuTot;

    double rxBps = 0.0, txBps = 0.0;
    [self sampleNetEn0Rx:&rxBps tx:&txBps];
    s.wifiRxBps = rxBps;
    s.wifiTxBps = txBps;

    [self refreshIpsCacheIfNeededWithUptimeMs:s.uptimeMs force:NO];
    s.newIpsCount = _cachedNewIps;
    s.totalIpsCount = _cachedTotalIps;

    if (includeSubsystems && s.kernelAvailable) {
        const size_t kSnapHdr = offsetof(Opd2515SubsysSnapshotV1, entries);
        size_t ssz = 0;
        void *sblob = readSysctlBlob("kern.opd2515.subsystems", kSnapHdr,
                                     sizeof(Opd2515SubsysSnapshotV1), &ssz);
        if (sblob) {
            uint32_t abi = 0, count = 0;
            memcpy(&abi, sblob, sizeof(abi));
            memcpy(&count,
                   static_cast<const uint8_t *>(sblob) + offsetof(Opd2515SubsysSnapshotV1, count),
                   sizeof(count));
            if (abi >= 1u && ssz >= kSnapHdr) {
                NSMutableArray<OPDSubsysEntry *> *list = [NSMutableArray arrayWithCapacity:count];
                for (uint32_t i = 0; i < count && i < OPD_SUBSYS_MAX_SLOTS; ++i) {
                    const size_t entOff = kSnapHdr + (size_t)i * sizeof(Opd2515SubsysEntryV1);
                    if (ssz < entOff + sizeof(Opd2515SubsysEntryV1)) break;
                    const auto *e = reinterpret_cast<const Opd2515SubsysEntryV1 *>(
                        static_cast<const uint8_t *>(sblob) + entOff);
                    OPDSubsysEntry *obj = [[OPDSubsysEntry alloc] init];
                    obj.subsysId = [NSString stringWithUTF8String:e->id] ?: @"";
                    obj.name = [NSString stringWithUTF8String:e->name] ?: @"";
                    obj.category = e->category;
                    obj.health = e->health;
                    obj.smmuCb = e->smmuCb;
                    obj.smmuFsr = e->smmuFsr;
                    obj.faultUptimeMs = e->faultUptimeMs;
                    obj.summary = [NSString stringWithUTF8String:e->summary] ?: @"";
                    NSMutableArray<OPDSubsysKv *> *kvs = [NSMutableArray arrayWithCapacity:e->kvCount];
                    for (uint8_t k = 0; k < e->kvCount && k < OPD_SUBSYS_MAX_KV; ++k) {
                        OPDSubsysKv *kv = [[OPDSubsysKv alloc] init];
                        kv.key = [NSString stringWithUTF8String:e->kv[k].key] ?: @"";
                        kv.val = [NSString stringWithUTF8String:e->kv[k].val] ?: @"";
                        kv.unit = [NSString stringWithUTF8String:e->kv[k].unit] ?: @"";
                        [kvs addObject:kv];
                    }
                    obj.kv = kvs;
                    [list addObject:obj];
                }
                _latestSubsystems = list;
            }
            free(sblob);
        }
    }

    _latestSample = s;
    _lastSampleTs = CACurrentMediaTime();

    OPDTelemetryHistoryPoint *pt = [[OPDTelemetryHistoryPoint alloc] init];
    pt.timestamp = [NSDate timeIntervalSinceReferenceDate];
    pt.powerW = fabs((double)s.powerMw) / 1000.0;
    pt.tsensMaxC = s.tsensMaxC;
    pt.cpuUsagePct = s.cpuTotalUsage * 100.0;
    pt.gpuBusyPct = (double)s.gpuBusyPct;
    pt.frameP99Ms = s.frameP99Ms;
    pt.fps = s.fps;
    pt.wifiRxKBps = s.wifiRxBps / 1024.0;
    pt.wifiTxKBps = s.wifiTxBps / 1024.0;
    pt.socPct = (double)s.socPct;
    pt.cpuPerfMhz = (double)s.cpuPerfMhz;
    pt.cpuPrimeMhz = (double)s.cpuPrimeMhz;
    pt.gpuMhz = (double)s.gpuMhz;
    [_history addObject:pt];
    if (_history.count > kMaxHistoryPoints) {
        [_history removeObjectAtIndex:0];
    }

    if (self.onSampleUpdated) {
        self.onSampleUpdated(_latestSample, _latestSubsystems);
    }
}

- (NSArray<OPDTelemetryHistoryPoint *> *)historyForWindowSeconds:(NSInteger)seconds {
    if (_history.count == 0) return @[];
    double cutoff = [NSDate timeIntervalSinceReferenceDate] - (double)MAX(seconds, 10);
    NSMutableArray<OPDTelemetryHistoryPoint *> *out = [NSMutableArray array];
    for (OPDTelemetryHistoryPoint *pt in _history) {
        if (pt.timestamp >= cutoff) [out addObject:pt];
    }
    return out;
}

static int32_t readSysctlInt(const char *name, int32_t defVal) {
    int32_t v = defVal;
    size_t sz = sizeof(v);
    if (sysctlbyname(name, &v, &sz, NULL, 0) != 0) return defVal;
    return v;
}

static BOOL writeSysctlInt(const char *name, int32_t val) {
    int32_t v = val;
    return sysctlbyname(name, NULL, NULL, &v, sizeof(v)) == 0;
}

- (BOOL)readAlsEnable { return readSysctlInt("kern.opd2515.als_enable", 0) != 0; }
- (BOOL)setAlsEnable:(BOOL)enable { return writeSysctlInt("kern.opd2515.als_enable", enable ? 1 : 0); }
- (int32_t)readChargeLimit { return readSysctlInt("kern.opd2515.charge_limit", 0); }
- (BOOL)setChargeLimit:(int32_t)value { return writeSysctlInt("kern.opd2515.charge_limit", value); }
- (BOOL)readHallEnable { return readSysctlInt("kern.opd2515.hall_enable", 0) != 0; }
- (BOOL)setHallEnable:(BOOL)enable { return writeSysctlInt("kern.opd2515.hall_enable", enable ? 1 : 0); }
- (int32_t)readFbPerfMode { return readSysctlInt("kern.opd2515.fb_perf", -1); }
- (BOOL)setFbPerfMode:(int32_t)mode { return writeSysctlInt("kern.opd2515.fb_perf", mode); }
- (int32_t)readThermalProfile {
    int32_t v = 0;
    size_t sz = sizeof(v);
    if (sysctlbyname("kern.opd2515.thermal_profile", &v, &sz, NULL, 0) != 0) return -1;
    return v;
}
- (BOOL)setThermalProfile:(int32_t)profile {
    if (profile < 0 || profile > 2) return NO;
    return writeSysctlInt("kern.opd2515.thermal_profile", profile);
}
- (int32_t)readLpm {
    int32_t v = 0;
    size_t sz = sizeof(v);
    if (sysctlbyname("kern.opd2515.lpm", &v, &sz, NULL, 0) != 0) return -1;
    return v;
}
- (int32_t)readUsbOtgMode { return readSysctlInt("kern.opd2515.usb_otg", -1); }
- (BOOL)setUsbOtgMode:(int32_t)mode { return writeSysctlInt("kern.opd2515.usb_otg", mode); }
- (int32_t)readUsbIdleTimeoutSec { return readSysctlInt("kern.opd2515.usb_idle_timeout", -1); }
- (BOOL)setUsbIdleTimeoutSec:(int32_t)sec { return writeSysctlInt("kern.opd2515.usb_idle_timeout", sec); }
- (int32_t)readUsbVbusMa { return readSysctlInt("kern.opd2515.usb_vbus_ma", -1); }
- (BOOL)setUsbVbusMa:(int32_t)ma { return writeSysctlInt("kern.opd2515.usb_vbus_ma", ma); }
- (nullable NSString *)readUsbStatusString {
    return [self readSysctlString:@"kern.opd2515.usb_status" maxBytes:1024];
}
- (int32_t)readTorchLevel { return readSysctlInt("kern.opd2515.torch_level", -1); }
- (BOOL)setTorchLevel:(int32_t)level { return writeSysctlInt("kern.opd2515.torch_level", level); }
- (int32_t)readTorchMa { return readSysctlInt("kern.opd2515.torch_ma", 0); }
- (nullable NSString *)readTorchStatusString {
    return [self readSysctlString:@"kern.opd2515.torch_status" maxBytes:512];
}

- (uint64_t)readKlogHead {
    uint64_t v = 0;
    size_t sz = sizeof(v);
    if (sysctlbyname("kern.opd2515.klog_head", &v, &sz, NULL, 0) != 0 || sz != sizeof(v)) {
        return 0;
    }
    return v;
}

- (uint32_t)readKlogRingSize {
    int32_t v = readSysctlInt("kern.opd2515.klog_size", 0);
    return (v > 0) ? (uint32_t)v : 0;
}

- (nullable NSData *)readKlogTailBytes:(NSUInteger)maxBytes {
    size_t sz = 0;
    if (maxBytes == 0) {
        if (sysctlbyname("kern.opd2515.klog", NULL, &sz, NULL, 0) != 0 || sz <= 1) {
            return nil;
        }
        if (sz > (1024u * 1024u + 1u)) sz = 1024u * 1024u + 1u;
    } else {
        NSUInteger clamped = MIN(maxBytes, (NSUInteger)(1024u * 1024u));
        sz = (size_t)clamped + 1u;
    }
    NSMutableData *buf = [NSMutableData dataWithLength:sz];
    if (!buf) return nil;
    size_t got = sz;
    if (sysctlbyname("kern.opd2515.klog", buf.mutableBytes, &got, NULL, 0) != 0 || got == 0) {
        return nil;
    }
    const uint8_t *bytes = (const uint8_t *)buf.bytes;
    while (got > 0 && bytes[got - 1] == 0) {
        got--;
    }
    buf.length = got;
    return buf;
}

- (nullable NSString *)readSysctlString:(NSString *)name maxBytes:(NSUInteger)maxBytes {
    if (name.length == 0) return nil;
    size_t sz = 0;
    const char *cname = name.UTF8String;
    if (sysctlbyname(cname, NULL, &sz, NULL, 0) != 0 || sz == 0) {
        return nil;
    }
    NSUInteger cap = (maxBytes > 0) ? maxBytes : (64u * 1024u);
    if (sz > cap) sz = cap;
    NSMutableData *buf = [NSMutableData dataWithLength:sz + 1u];
    if (!buf) return nil;
    size_t got = sz;
    if (sysctlbyname(cname, buf.mutableBytes, &got, NULL, 0) != 0) {
        return nil;
    }
    uint8_t *b = (uint8_t *)buf.mutableBytes;
    b[MIN(got, sz)] = 0;
    return [NSString stringWithUTF8String:(const char *)b]
        ?: [[NSString alloc] initWithBytes:b length:MIN(got, sz) encoding:NSISOLatin1StringEncoding];
}

- (NSArray<NSString *> *)recentIpsPathsWithLimit:(NSUInteger)limit {
    NSUInteger maxCount = (limit > 0) ? limit : 5;
    NSString *userDir = [@"~/Library/Logs/DiagnosticReports" stringByExpandingTildeInPath];
    NSArray<NSString *> *dirs = @[
        @"/Library/Logs/DiagnosticReports",
        @"/Library/Logs/DiagnosticReports/Retired",
        userDir ?: @"",
        userDir.length > 0 ? [userDir stringByAppendingPathComponent:@"Retired"] : @""
    ];
    NSMutableArray<NSDictionary *> *panics = [NSMutableArray array];
    NSMutableArray<NSDictionary *> *others = [NSMutableArray array];
    NSMutableSet<NSString *> *seenDirs = [NSMutableSet set];
    NSMutableSet<NSString *> *seenNames = [NSMutableSet set];
    NSFileManager *fm = [NSFileManager defaultManager];
    for (NSString *dir in dirs) {
        if (dir.length == 0 || [seenDirs containsObject:dir]) continue;
        [seenDirs addObject:dir];
        for (NSString *fn in [fm contentsOfDirectoryAtPath:dir error:nil]) {
            if (![fn hasSuffix:@".ips"]) continue;
            if ([seenNames containsObject:fn]) continue;
            NSString *full = [dir stringByAppendingPathComponent:fn];
            BOOL isDir = NO;
            if (![fm fileExistsAtPath:full isDirectory:&isDir] || isDir) continue;
            [seenNames addObject:fn];
            NSDictionary *attrs = [fm attributesOfItemAtPath:full error:nil];
            NSDate *mt = attrs[NSFileModificationDate] ?: [NSDate distantPast];
            NSString *lower = fn.lowercaseString;
            if ([lower hasPrefix:@"panic-"] || [lower hasPrefix:@"panic_"]) {
                [panics addObject:@{ @"path": full, @"mtime": mt }];
            } else {
                [others addObject:@{ @"path": full, @"mtime": mt }];
            }
        }
    }
    NSComparator byNewest = ^NSComparisonResult(NSDictionary *a, NSDictionary *b) {
        return [b[@"mtime"] compare:a[@"mtime"]];
    };
    [panics sortUsingComparator:byNewest];
    [others sortUsingComparator:byNewest];
    NSMutableArray<NSString *> *out = [NSMutableArray arrayWithCapacity:maxCount];
    // Always preserve up to 4 newest kernel panic reports first so user-space crash loops never evict them.
    for (NSUInteger i = 0; i < panics.count && i < 4 && out.count < maxCount; ++i) {
        [out addObject:panics[i][@"path"]];
    }
    for (NSUInteger i = 0; i < others.count && out.count < maxCount; ++i) {
        [out addObject:others[i][@"path"]];
    }
    return out;
}

- (NSArray<NSString *> *)recentHangDiagPathsWithLimit:(NSUInteger)limit {
    NSUInteger maxCount = (limit > 0) ? limit : 16;
    NSString *userDir = [@"~/Library/Logs/DiagnosticReports" stringByExpandingTildeInPath];
    NSArray<NSString *> *dirs = @[
        @"/Library/Logs/DiagnosticReports",
        @"/Library/Logs/DiagnosticReports/Retired",
        userDir ?: @"",
        userDir.length > 0 ? [userDir stringByAppendingPathComponent:@"Retired"] : @""
    ];
    NSMutableArray<NSDictionary *> *items = [NSMutableArray array];
    NSMutableSet<NSString *> *seenDirs = [NSMutableSet set];
    NSMutableSet<NSString *> *seenNames = [NSMutableSet set];
    NSFileManager *fm = [NSFileManager defaultManager];
    for (NSString *dir in dirs) {
        if (dir.length == 0 || [seenDirs containsObject:dir]) continue;
        [seenDirs addObject:dir];
        for (NSString *fn in [fm contentsOfDirectoryAtPath:dir error:nil]) {
            if (!([fn hasSuffix:@".spin"] || [fn hasSuffix:@".hang"] || [fn hasSuffix:@".diag"])) continue;
            if ([seenNames containsObject:fn]) continue;
            NSString *full = [dir stringByAppendingPathComponent:fn];
            BOOL isDir = NO;
            if (![fm fileExistsAtPath:full isDirectory:&isDir] || isDir) continue;
            [seenNames addObject:fn];
            NSDictionary *attrs = [fm attributesOfItemAtPath:full error:nil];
            NSDate *mt = attrs[NSFileModificationDate] ?: [NSDate distantPast];
            [items addObject:@{ @"path": full, @"mtime": mt }];
        }
    }
    [items sortUsingComparator:^NSComparisonResult(NSDictionary *a, NSDictionary *b) {
        return [b[@"mtime"] compare:a[@"mtime"]];
    }];
    NSMutableArray<NSString *> *out = [NSMutableArray arrayWithCapacity:MIN(items.count, maxCount)];
    for (NSUInteger i = 0; i < items.count && i < maxCount; ++i) {
        [out addObject:items[i][@"path"]];
    }
    return out;
}

- (uint64_t)readBootTimeEpochSec {
    struct timeval tv = {};
    size_t sz = sizeof(tv);
    if (sysctlbyname("kern.boottime", &tv, &sz, NULL, 0) != 0 || tv.tv_sec <= 0) {
        return 0;
    }
    return (uint64_t)tv.tv_sec;
}

- (NSDictionary<NSString *, id> *)buildSanitizedSnapshotDictionary {
    [self sampleNowIncludeSubsystems:YES];
    [self refreshIpsCacheIfNeededWithUptimeMs:_latestSample.uptimeMs force:YES];

    NSDateFormatter *df = [[NSDateFormatter alloc] init];
    df.dateFormat = @"yyyyMMdd-HHmmss";
    NSString *stamp = [df stringFromDate:[NSDate date]];
    OPDCoreTelemetrySample *s = _latestSample;
    NSMutableArray *smmuList = [NSMutableArray array];
    for (uint32_t i = 0; i < OPD_SMMU_LED_COUNT && i < s.smmuCbFsr.count; ++i) {
        int cb = opd_smmu_led_cb_number(i);
        uint32_t fsr = s.smmuCbFsr[i].unsignedIntValue;
        [smmuList addObject:@{
            @"cb": @(cb),
            @"fsr": [NSString stringWithFormat:@"0x%08x", fsr],
            @"fault": @(opd_smmu_cb_fsr_is_fault(cb, fsr) != 0)
        }];
    }
    NSMutableArray *subList = [NSMutableArray array];
    for (OPDSubsysEntry *e in _latestSubsystems) {
        [subList addObject:@{
            @"id": e.subsysId,
            @"name": e.name,
            @"health": @(e.health),
            @"smmuCb": @(e.smmuCb),
            @"smmuFsr": [NSString stringWithFormat:@"0x%08x", e.smmuFsr],
            @"summary": e.summary
        }];
    }
    NSMutableDictionary *pids = [NSMutableDictionary dictionary];
    for (NSString *pname in @[@"WindowServer", @"airportd", @"bluetoothd", @"coreaudiod", @"OPDTouchControl"]) {
        NSArray<NSRunningApplication *> *apps = [NSRunningApplication runningApplicationsWithBundleIdentifier:
            [pname isEqualToString:@"OPDTouchControl"] ? @"org.unixnu.OPDTouchControl" : @""];
        if (apps.count > 0) {
            pids[pname] = @(apps.firstObject.processIdentifier);
        } else {
            NSString *cmd = [NSString stringWithFormat:@"/usr/bin/pgrep -x '%@' | head -n 1", pname];
            FILE *fp = popen(cmd.UTF8String, "r");
            int pid = 0;
            if (fp) {
                char buf[32] = {0};
                if (fgets(buf, sizeof(buf), fp)) pid = atoi(buf);
                pclose(fp);
            }
            pids[pname] = @(pid);
        }
    }
    return @{
        @"generatedAt": stamp,
        @"sanitized": @YES,
        @"kernelAvailable": @(s.kernelAvailable),
        @"uptimeMs": @(s.uptimeMs),
        @"buildInfo": [self readSysctlString:@"kern.opd2515.build_info" maxBytes:768] ?: @"",
        @"core": @{
            @"cpuPerfMhz": @(s.cpuPerfMhz),
            @"cpuPrimeMhz": @(s.cpuPrimeMhz),
            @"tsensMaxC": @(s.tsensMaxC),
            @"thermalPressure": @(s.thermalPressure),
            @"gpuMhz": @(s.gpuMhz),
            @"gpuBusyPct": @(s.gpuBusyPct),
            @"gpuIfpcPct": @(s.gpuIfpcPct),
            @"dpuRefreshHz": @(s.dpuRefreshHz),
            @"fps": @(s.fps),
            @"frameP99Ms": @(s.frameP99Ms),
            @"scanOvl": @(s.scanOvl),
            @"socPct": @(s.socPct),
            @"powerMw": @(s.powerMw),
            @"vbatMv": @(s.vbatMv),
            @"ibatMa": @(s.ibatMa),
            @"chgLimitOn": @(s.chgLimitOn),
            @"chgLimitPct": @(s.chgLimitPct),
            @"smmuErrCount": @(s.smmuErrCount),
            @"subsysFaultMask": [NSString stringWithFormat:@"0x%x", s.subsysFaultMask],
            @"cpuOppHistAvailable": @(s.cpuOppHistAvailable),
            @"cpuOpp": cpuOppJsonArray(s.cpuOpp ?: @[])
        },
        @"smmu": smmuList,
        @"subsystems": subList,
        @"daemons": pids,
        @"newIpsCount": @(_cachedNewIps),
        @"newIpsFiles": _cachedNewIpsNames ?: @[]
    };
}

- (NSString *)buildSanitizedSnapshotMarkdown {
    NSDateFormatter *df = [[NSDateFormatter alloc] init];
    df.dateFormat = @"yyyyMMdd-HHmmss";
    NSString *stamp = [df stringFromDate:[NSDate date]];
    OPDCoreTelemetrySample *s = _latestSample;
    NSMutableString *md = [NSMutableString string];
    [md appendFormat:@"# OPD2515 硬件体检报告 (%@)\n\n", stamp];
    NSString *binfo = [self readSysctlString:@"kern.opd2515.build_info" maxBytes:768];
    if (binfo.length > 0) {
        [md appendFormat:@"- **Build**: `%@`\n", binfo];
    }
    [md appendFormat:@"- **Uptime**: %.1f s | **SMMU Errors**: `%u` | **New .ips**: `%ld`\n",
                     s.uptimeMs / 1000.0, s.smmuErrCount, (long)_cachedNewIps];
    [md appendFormat:@"- **CPU**: Perf `%u MHz` / Prime `%u MHz` | **TSENS Max**: `%.1f °C`\n",
                     s.cpuPerfMhz, s.cpuPrimeMhz, s.tsensMaxC];
    [md appendFormat:@"- **GPU**: `%u MHz` (busy `%u%%`, IFPC `%u%%`) | **Display**: `%u Hz`, `%.1f fps`, `P99 %.2f ms`\n",
                     s.gpuMhz, s.gpuBusyPct, s.gpuIfpcPct, s.dpuRefreshHz, s.fps, s.frameP99Ms];
    [md appendFormat:@"- **Battery**: `%u%%`, `%d mW`, `%d mV`, `%d mA`, limit `%s (%u%%)`\n",
                     s.socPct, s.powerMw, s.vbatMv, s.ibatMa, s.chgLimitOn ? "ON" : "OFF", s.chgLimitPct];
    if (s.cpuOppHistAvailable && s.cpuOpp.count > 0) {
        [md appendString:@"- **CPU OPP residency**:\n"];
        for (OPDCpuOppDomain *d in s.cpuOpp) {
            [md appendFormat:@"  - domain `%u` idx `%u` khz `%@` ms `%@`\n",
                             d.domain, d.curLevelIdx, d.levelsKhz, d.residencyMs];
        }
    }
    [md appendString:@"\n## 子系统状态\n\n| ID | 名称 | 状态 | SMMU | 摘要 |\n|---|---|---|---|---|\n"];
    static const char *const kH[] = { "OK", "WARN", "FAULT", "SLEEP", "OFF" };
    for (OPDSubsysEntry *e in _latestSubsystems) {
        NSString *hn = (e.health < 5) ? [NSString stringWithUTF8String:kH[e.health]] : @"?";
        NSString *cb = (e.smmuCb >= 0) ? [NSString stringWithFormat:@"CB%d (`0x%x`)", e.smmuCb, e.smmuFsr] : @"-";
        [md appendFormat:@"| `%@` | %@ | %@ | %@ | %@ |\n", e.subsysId, e.name, hn, cb, e.summary];
    }
    return md;
}

- (nullable NSString *)exportSanitizedReportWithError:(NSError *_Nullable *_Nullable)error {
    NSDictionary *payload = [self buildSanitizedSnapshotDictionary];
    NSString *stamp = payload[@"generatedAt"] ?: @"now";
    NSString *desktop = [NSSearchPathForDirectoriesInDomains(NSDesktopDirectory, NSUserDomainMask, YES) firstObject] ?: @"/tmp";
    NSString *base = [desktop stringByAppendingPathComponent:[NSString stringWithFormat:@"opd2515-hw-report-%@", stamp]];
    NSString *jsonPath = [base stringByAppendingString:@".json"];
    NSString *mdPath = [base stringByAppendingString:@".md"];

    NSData *jdata = [NSJSONSerialization dataWithJSONObject:payload options:NSJSONWritingPrettyPrinted error:error];
    if (!jdata || ![jdata writeToFile:jsonPath options:NSDataWritingAtomic error:error]) return nil;

    NSString *md = [self buildSanitizedSnapshotMarkdown];
    if (![md writeToFile:mdPath atomically:YES encoding:NSUTF8StringEncoding error:error]) return nil;
    return base;
}

+ (BOOL)smmuFsrIsFault:(uint32_t)fsr forCb:(int32_t)cb {
    return opd_smmu_cb_fsr_is_fault(cb, fsr) != 0;
}

+ (BOOL)smmuFsrIsPresent:(uint32_t)fsr {
    return opd_smmu_fsr_is_present(fsr) != 0;
}

+ (NSString *)tsensSensorNameAtIndex:(NSInteger)index {
    if (index < 0 || index >= 49) return [NSString stringWithFormat:@"tsens-%ld", (long)index];
    return [NSString stringWithUTF8String:kTsensNames[index]];
}

@end
