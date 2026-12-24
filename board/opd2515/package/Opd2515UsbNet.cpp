// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515): independent USB-C CDC-ECM management NIC en1
// (IOEthernetController of com.apple.iokit.IONetworkingFamily, verified against net-ether-26C5035r.json).
//
// Physically isolated from built-in Wi-Fi en0 (Opd2515Ethernet):
//   - Consumes board.toml usbnet=1 + sm8845_usbnet_* DWC3 CDC-ECM ring
//   - Plain IOEthernetController (no IO80211Controller / IFNET_SUBFAMILY_WIFI)
//   - Explicit IOBuiltin = false, fixed unit en1 (network-interface-unit-en = 1)
//   - Fixed locally administered MAC 02:4f:50:44:25:17 (distinct from Wi-Fi en0 and host-side ECM
//     02:4f:50:44:25:16) -> deterministic IPv6 Link-Local fe80::4f:50ff:fe44:2517 (zero sudo/DHCP/route impact).
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOKitKeys.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSData.h>
#include <pexpert/pexpert.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <sys/kpi_mbuf.h>
#include <sys/socket.h>
#include <net/kpi_interface.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-anon-enum-enum-conversion"
#define __PRIVATE_SPI__
#include <IOKit/network/IOEthernetController.h>
#include <IOKit/network/IOEthernetInterface.h>
#include <IOKit/network/IONetworkMedium.h>
#include <IOKit/network/IOOutputQueue.h>
#pragma clang diagnostic pop

#include "Opd2515NetProto.h"
#include "Opd2515Suspend.h"

static_assert(sizeof(IOEthernetController) == OPD2515_ETHERNET_CONTROLLER_SIZE,
              "IOEthernetController size must match 26C5035r collection");

extern kmod_info_t g_kernel_kmod_info;
extern "C" int opd2515_lpm_is_sleeping(void);
extern "C" int opd2515_buttons_is_sleep_paced(void);
extern "C" {
void opd2515_usbnet_static_init(void) __asm__("__GLOBAL__sub_I_Opd2515UsbNet.cpp");
volatile int opd2515_usbnet_state = 0;
int      sm8845_usbnet_active(void);
int      sm8845_usbnet_tx(const void *buf, uint32_t len);
uint32_t sm8845_usbnet_rx(void *buf, uint32_t cap);
void     sm8845_usbnet_get_stats(uint32_t *active, uint32_t *alt, uint32_t *filter,
                                 uint64_t *tx_ok, uint64_t *tx_drop, uint64_t *tx_bytes,
                                 uint64_t *rx_ok, uint64_t *rx_drop, uint64_t *rx_bytes);
void     sm8845_usbcon_register_cmd(int (*fn)(const char *line));
void     sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
}

namespace {

constexpr UInt64   kUsbNetLinkSpeedBps = 480ULL * 1000 * 1000; // USB 2.0 HS CDC-ECM
constexpr uint32_t kUsbNetFrameCap     = 1536u;
// Screen-off sleep-pacing: while the system is sleep-paced and en1 has seen no
// traffic within this window, relax the RX poll to a low-wakeup cadence. Active
// SSH-over-USB sessions keep a 20ms poll (never degraded), and any RX/TX re-arms it.
constexpr uint64_t kUsbNetPacedIdleNs  = 2000000000ULL;  // 2 s
// Locally administered device MAC -> EUI-64 IPv6 Link-Local fe80::4f:50ff:fe44:2517
constexpr uint8_t  kUsbNetMac[6]       = { 0x02, 0x4f, 0x50, 0x44, 0x25, 0x17 };

}  // namespace

class Opd2515UsbNet : public IOEthernetController {
    OSDeclareDefaultStructors(Opd2515UsbNet)

    IOEthernetInterface   *fInterface = nullptr;
    const IONetworkMedium *fMedium    = nullptr;
    IOLock                *fTxLock    = nullptr;
    uint8_t               *fTxBuf     = nullptr;
    uint8_t               *fRxBuf     = nullptr;
    uint8_t                fAddress[6] = {};
    volatile uint32_t      fEnabled   = 0;
    volatile uint32_t      fStopping  = 0;
    uint64_t               fTxCalls   = 0;
    uint64_t               fRxDelivered = 0;
    uint64_t               fRxErrs    = 0;
    uint16_t               fLastTxEth = 0;
    uint16_t               fLastRxEth = 0;
    uint32_t               fLastRxLen = 0;
    volatile uint64_t      fLastActivityAbs = 0;  // mach_absolute_time() of last TX/RX
    IOLock                *fSusLock   = nullptr;
    int                    fSusEvt    = 0;
    opd2515_net_sus::Machine fSus{};
    volatile uint32_t      fTxInflight = 0;
    volatile uint32_t      fRxInflight = 0;
    uint32_t               fPowerReg  = 0;

    static void rxWorkerEntry(void *arg, wait_result_t) {
        static_cast<Opd2515UsbNet *>(arg)->rxLoop();
        thread_terminate(current_thread());
    }

    // Idle wait abortable by s2idle off()/on() (IOSleep cannot be woken).
    void waitMs(uint32_t ms) {
        if (!fSusLock || ms == 0u) {
            if (ms) IOSleep(ms);
            return;
        }
        IOLockLock(fSusLock);
        if (fSus.gated || __atomic_load_n(&fStopping, __ATOMIC_ACQUIRE)) {
            IOLockUnlock(fSusLock);
            return;
        }
        uint64_t abs = 0;
        nanoseconds_to_absolutetime(static_cast<uint64_t>(ms) * 1000000ULL, &abs);
        IOLockSleepDeadline(fSusLock, &fSusEvt, mach_absolute_time() + abs, THREAD_UNINT);
        IOLockUnlock(fSusLock);
    }

    void parkWhileGated() {
        if (!fSusLock) return;
        IOLockLock(fSusLock);
        while (fSus.gated && !__atomic_load_n(&fStopping, __ATOMIC_ACQUIRE)) {
            IOLockSleep(fSusLock, &fSusEvt, THREAD_UNINT);
        }
        IOLockUnlock(fSusLock);
    }

    void rxLoop() {
        while (!__atomic_load_n(&fStopping, __ATOMIC_ACQUIRE)) {
            if (fSusLock) {
                IOLockLock(fSusLock);
                const int gated = fSus.gated;
                IOLockUnlock(fSusLock);
                if (gated) {
                    parkWhileGated();
                    continue;
                }
            }
            if (!__atomic_load_n(&fEnabled, __ATOMIC_ACQUIRE) || !fInterface || !fRxBuf || !sm8845_usbnet_active()) {
                const bool lpm = opd2515_lpm_is_sleeping() != 0;
                const bool paced = opd2515_buttons_is_sleep_paced() != 0;
                waitMs((lpm || paced) ? 250u : 20u);
                continue;
            }
            __atomic_fetch_add(&fRxInflight, 1u, __ATOMIC_SEQ_CST);
            uint32_t batch = 0;
            while (batch < 16u) {
                uint32_t len = sm8845_usbnet_rx(fRxBuf, kUsbNetFrameCap);
                if (len < 14u) break;
                mbuf_t m = allocatePacket(len);
                if (!m) { fRxErrs++; break; }
                if (mbuf_copyback(m, 0, len, fRxBuf, MBUF_DONTWAIT) != 0) {
                    freePacket(m);
                    fRxErrs++;
                    break;
                }
                fLastRxEth = static_cast<uint16_t>((fRxBuf[12] << 8) | fRxBuf[13]);
                fLastRxLen = len;
                fInterface->inputPacket(m, len);
                fRxDelivered++;
                batch++;
            }
            __atomic_fetch_sub(&fRxInflight, 1u, __ATOMIC_SEQ_CST);
            if (batch > 0) {
                __atomic_store_n(&fLastActivityAbs, mach_absolute_time(), __ATOMIC_RELAXED);
                waitMs(1u);
                continue;
            }
            uint32_t ms;
            if (opd2515_lpm_is_sleeping()) {
                ms = 200u;
            } else if (opd2515_buttons_is_sleep_paced()) {
                // Screen off & sleep-paced: keep an active en1 (recent RX/TX) at 20ms
                // so SSH-over-USB stays responsive, and only relax to 250ms once idle.
                const uint64_t last = __atomic_load_n(&fLastActivityAbs, __ATOMIC_RELAXED);
                uint64_t idle_ns = 0;
                if (last != 0) {
                    absolutetime_to_nanoseconds(mach_absolute_time() - last, &idle_ns);
                }
                ms = (last != 0 && idle_ns < kUsbNetPacedIdleNs) ? 20u : 250u;
            } else {
                ms = 4u;
            }
            waitMs(ms);
        }
    }

    int powerPrepare() {
        if (!fSusLock) return 0;
        IOLockLock(fSusLock);
        fSus.inflightTx = __atomic_load_n(&fTxInflight, __ATOMIC_SEQ_CST);
        fSus.inflightRx = __atomic_load_n(&fRxInflight, __ATOMIC_SEQ_CST);
        const int rc = opd2515_net_sus::prepare(fSus);
        IOLockUnlock(fSusLock);
        return rc;
    }

    int powerOff() {
        // prio 40: stop en1 poll BEFORE UFS (50) quiesce. Do not tear CDC-ECM
        // endpoints — enumeration stays so on() just resumes the rx thread.
        if (!fSusLock) return -1;
        IOLockLock(fSusLock);
        const int started = opd2515_net_sus::beginOff(fSus);
        IOLockUnlock(fSusLock);
        if (started < 0) return started;
        IOLockWakeup(fSusLock, &fSusEvt, false);
        for (;;) {
            const uint32_t inf = __atomic_load_n(&fTxInflight, __ATOMIC_SEQ_CST) |
                                 __atomic_load_n(&fRxInflight, __ATOMIC_SEQ_CST);
            IOLockLock(fSusLock);
            const int d = opd2515_net_sus::drainTick(fSus, inf, 1u);
            IOLockUnlock(fSusLock);
            if (d == 1) break;
            if (d < 0) {
                sm8845_usbcon_printf("[usbnet] s2idle OFF drain timeout inf=%u — cancel\r\n", inf);
                return -1;
            }
            IOSleep(1);
        }
        IOLockLock(fSusLock);
        const int g = opd2515_net_sus::markGated(fSus);
        IOLockUnlock(fSusLock);
        sm8845_usbcon_printf("[usbnet] s2idle OFF gated=%d (rx parked, endpoints up)\r\n", g);
        return (g < 0) ? -1 : 0;
    }

    int powerOn() {
        if (!fSusLock) return 0;
        IOLockLock(fSusLock);
        const int need = opd2515_net_sus::beginOn(fSus);
        if (need == 0) {
            IOLockUnlock(fSusLock);
            return 0;
        }
        opd2515_net_sus::finishOn(fSus);
        IOLockWakeup(fSusLock, &fSusEvt, false);
        IOLockUnlock(fSusLock);
        sm8845_usbcon_printf("[usbnet] s2idle ON (rx poll restored)\r\n");
        return 0;
    }

    static int powerPrepareThunk(void *c) {
        return static_cast<Opd2515UsbNet *>(c)->powerPrepare();
    }
    static int powerOffThunk(void *c) {
        return static_cast<Opd2515UsbNet *>(c)->powerOff();
    }
    static int powerOnThunk(void *c) {
        return static_cast<Opd2515UsbNet *>(c)->powerOn();
    }

    void registerPowerContract() {
        if (__atomic_exchange_n(&fPowerReg, 1u, __ATOMIC_ACQ_REL) != 0u) return;
        opd2515_net_sus::init(fSus, opd2515_net_sus::kUsbNet);
        static Opd2515PowerDriver kDrv = {
            "usbnet", kOpdPrioNet, 1u,
            powerPrepareThunk, powerOffThunk, powerOnThunk, nullptr
        };
        kDrv.ctx = this;
        const int rc = opd2515_power_register(&kDrv);
        sm8845_usbcon_printf("[usbnet] power contract register rc=%d (prio=%u)\r\n", rc, kOpdPrioNet);
    }

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    UInt32 getFeatures() const override { return kIONetworkFeatureNoBSDWait; }

    IOReturn getHardwareAddress(IOEthernetAddress *out) override {
        if (!out) return kIOReturnBadArgument;
        memcpy(out->bytes, fAddress, sizeof(fAddress));
        return kIOReturnSuccess;
    }

    IOReturn enable(IONetworkInterface *) override {
        __atomic_store_n(&fLastActivityAbs, mach_absolute_time(), __ATOMIC_RELAXED);
        __atomic_store_n(&fEnabled, 1u, __ATOMIC_RELEASE);
        setLinkStatus(kIONetworkLinkValid | kIONetworkLinkActive, fMedium, kUsbNetLinkSpeedBps);
        return kIOReturnSuccess;
    }

    IOReturn disable(IONetworkInterface *) override {
        __atomic_store_n(&fEnabled, 0u, __ATOMIC_RELEASE);
        setLinkStatus(kIONetworkLinkValid, nullptr);
        return kIOReturnSuccess;
    }

    // Return Darwin errno_t directly (0, ENOBUFS, EINVAL), never kIOReturnOutputDropped (1 == EPERM).
    UInt32 outputPacket(mbuf_t packet, void *) override {
        if (!packet) return EINVAL;
        fTxCalls++;
        if (!__atomic_load_n(&fEnabled, __ATOMIC_ACQUIRE) || !fTxBuf || !fTxLock || !sm8845_usbnet_active() ||
            (fSusLock && fSus.gated)) {
            freePacket(packet);
            return ENOBUFS;
        }
        // TX keeps the en1 debug/SSH path "recently active" so the RX poll stays at
        // its responsive cadence while a session is up, even with the screen off.
        __atomic_store_n(&fLastActivityAbs, mach_absolute_time(), __ATOMIC_RELAXED);
        size_t total = mbuf_pkthdr_len(packet);
        if (total < 14u || total > kUsbNetFrameCap) {
            freePacket(packet);
            return EINVAL;
        }
        __atomic_fetch_add(&fTxInflight, 1u, __ATOMIC_SEQ_CST);
        IOLockLock(fTxLock);
        int sent = 0;
        if (mbuf_copydata(packet, 0, total, fTxBuf) == 0) {
            fLastTxEth = static_cast<uint16_t>((fTxBuf[12] << 8) | fTxBuf[13]);
            sent = sm8845_usbnet_tx(fTxBuf, static_cast<uint32_t>(total));
        }
        IOLockUnlock(fTxLock);
        __atomic_fetch_sub(&fTxInflight, 1u, __ATOMIC_SEQ_CST);
        freePacket(packet);
        return sent ? 0u : static_cast<UInt32>(ENOBUFS);
    }

    void printStatus() const {
        uint32_t act = 0, alt = 0, flt = 0;
        uint64_t txOk = 0, txDrp = 0, txB = 0, rxOk = 0, rxDrp = 0, rxB = 0;
        sm8845_usbnet_get_stats(&act, &alt, &flt, &txOk, &txDrp, &txB, &rxOk, &rxDrp, &rxB);
        ifnet_t ifp = fInterface ? fInterface->getIfnet() : nullptr;
        uint32_t flags = ifp ? static_cast<uint32_t>(ifnet_flags(ifp)) : 0u;
        uint8_t ip4[4] = {};
        bool has4 = false;
        bool has6 = false;
        if (ifp) {
            ifaddr_t *addrs = nullptr;
            if (ifnet_get_address_list_family(ifp, &addrs, AF_INET) == 0 && addrs) {
                for (size_t i = 0; addrs[i] != nullptr; ++i) {
                    struct sockaddr sa;
                    memset(&sa, 0, sizeof(sa));
                    if (ifaddr_address(addrs[i], &sa, sizeof(sa)) == 0 && sa.sa_family == AF_INET) {
                        memcpy(ip4, sa.sa_data + 2, 4u);
                        has4 = true;
                        break;
                    }
                }
                ifnet_free_address_list(addrs);
            }
            addrs = nullptr;
            if (ifnet_get_address_list_family(ifp, &addrs, AF_INET6) == 0 && addrs) {
                has6 = (addrs[0] != nullptr);
                ifnet_free_address_list(addrs);
            }
        }
        const uint64_t lastAct = __atomic_load_n(&fLastActivityAbs, __ATOMIC_RELAXED);
        uint32_t idleMs = 0;
        if (lastAct != 0) {
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(mach_absolute_time() - lastAct, &ns);
            idleMs = static_cast<uint32_t>(ns / 1000000ULL);
        }
        sm8845_usbcon_printf(
            "[net] en1 (USB-C ECM): mac=%02x:%02x:%02x:%02x:%02x:%02x en=%u flg=0x%x ipv6=%u ip4=%u.%u.%u.%u(%u) usb(act=%u alt=%u flt=0x%x) tx=%llu(ok=%llu drp=%llu %lluB eth=0x%04x) rx=%llu(ok=%llu drp=%llu err=%llu %lluB eth=0x%04x len=%u) paced=%u lpm=%u idle=%ums\r\n",
            fAddress[0], fAddress[1], fAddress[2], fAddress[3], fAddress[4], fAddress[5],
            __atomic_load_n(&fEnabled, __ATOMIC_ACQUIRE), flags, has6 ? 1u : 0u,
            ip4[0], ip4[1], ip4[2], ip4[3], has4 ? 1u : 0u,
            act, alt, flt,
            (unsigned long long)fTxCalls, (unsigned long long)txOk, (unsigned long long)txDrp,
            (unsigned long long)txB, fLastTxEth,
            (unsigned long long)fRxDelivered, (unsigned long long)rxOk, (unsigned long long)rxDrp,
            (unsigned long long)fRxErrs, (unsigned long long)rxB, fLastRxEth, fLastRxLen,
            (opd2515_buttons_is_sleep_paced() != 0) ? 1u : 0u,
            (opd2515_lpm_is_sleeping() != 0) ? 1u : 0u, idleMs);
    }

    IOReturn setPromiscuousMode(bool) override { return kIOReturnSuccess; }
    IOReturn setMulticastMode(bool) override { return kIOReturnSuccess; }
    IOReturn setMulticastList(IOEthernetAddress *, UInt32) override { return kIOReturnSuccess; }
};

OSDefineMetaClassAndStructors(Opd2515UsbNet, IOEthernetController)

static Opd2515UsbNet *volatile gUsbNetController = nullptr;

static int opd2515UsbNetCmd(const char *line) {
    if (strcmp(line, "usbnet") != 0 && strncmp(line, "usbnet ", 7) != 0) return 0;
    Opd2515UsbNet *c = __atomic_load_n(&gUsbNetController, __ATOMIC_ACQUIRE);
    sm8845_usbcon_printf("\r\n");
    if (c) c->printStatus();
    else sm8845_usbcon_printf("[net] en1 (USB-C ECM) not started (state=%d)\r\n", opd2515_usbnet_state);
    return 1;
}

bool Opd2515UsbNet::start(IOService *provider) {
    memcpy(fAddress, kUsbNetMac, sizeof(fAddress));
    if (!IOEthernetController::start(provider)) return false;

    fTxLock = IOLockAlloc();
    fSusLock = IOLockAlloc();
    fTxBuf = static_cast<uint8_t *>(IOMallocData(kUsbNetFrameCap));
    fRxBuf = static_cast<uint8_t *>(IOMallocData(kUsbNetFrameCap));
    if (!fTxLock || !fSusLock || !fTxBuf || !fRxBuf) return false;

    OSDictionary *media = OSDictionary::withCapacity(1);
    IONetworkMedium *autoMed = IONetworkMedium::medium(
        static_cast<IOMediumType>(kIOMediumEthernetAuto) | static_cast<IOMediumType>(kIOMediumOptionFullDuplex),
        kUsbNetLinkSpeedBps);
    bool ok = media && autoMed && IONetworkMedium::addMedium(media, autoMed) && publishMediumDictionary(media);
    fMedium = ok ? IONetworkMedium::getMediumWithType(getMediumDictionary(), autoMed->getType()) : nullptr;
    OSSafeReleaseNULL(autoMed);
    OSSafeReleaseNULL(media);
    if (!ok || !fMedium || !setSelectedMedium(fMedium)) return false;

    setLinkStatus(kIONetworkLinkValid | kIONetworkLinkActive, fMedium, kUsbNetLinkSpeedBps);
    setProperty("IOBuiltin", false);

    // Bind explicitly to en1 so en0 remains strictly reserved for built-in Wi-Fi.
    const uint32_t unit = 1u;
    if (OSData *reserved = OSData::withBytes(&unit, sizeof(unit))) {
        setProperty("network-interface-unit-en", reserved);
        reserved->release();
    }

    if (!attachInterface(reinterpret_cast<IONetworkInterface **>(&fInterface), false)) {
        return false;
    }
    fInterface->setProperty("IOBuiltin", false);
    fInterface->setProperty("IOInterfaceName", "en1");
    fInterface->registerService();
    __atomic_store_n(&gUsbNetController, this, __ATOMIC_RELEASE);
    sm8845_usbcon_register_cmd(opd2515UsbNetCmd);

    thread_t rxTh = nullptr;
    if (kernel_thread_start(rxWorkerEntry, this, &rxTh) == KERN_SUCCESS) {
        thread_deallocate(rxTh);
    }
    registerPowerContract();

    IOLog("OPD2515-UsbNet: management en1 registered (MAC %02x:%02x:%02x:%02x:%02x:%02x, IOBuiltin=false)\n",
          fAddress[0], fAddress[1], fAddress[2], fAddress[3], fAddress[4], fAddress[5]);
    sm8845_usbcon_printf("[usbnet] en1 registered (MAC %02x:%02x:%02x:%02x:%02x:%02x, LL fe80::4f:50ff:fe44:2517)\r\n",
                         fAddress[0], fAddress[1], fAddress[2], fAddress[3], fAddress[4], fAddress[5]);
    return true;
}

void Opd2515UsbNet::stop(IOService *provider) {
    __atomic_store_n(&fStopping, 1u, __ATOMIC_RELEASE);
    if (fSusLock) IOLockWakeup(fSusLock, &fSusEvt, false);
    if (fInterface) {
        detachInterface(fInterface);
        OSSafeReleaseNULL(fInterface);
    }
    IOEthernetController::stop(provider);
}

void Opd2515UsbNet::free() {
    if (fTxBuf) { IOFreeData(fTxBuf, kUsbNetFrameCap); fTxBuf = nullptr; }
    if (fRxBuf) { IOFreeData(fRxBuf, kUsbNetFrameCap); fRxBuf = nullptr; }
    if (fTxLock) { IOLockFree(fTxLock); fTxLock = nullptr; }
    if (fSusLock) { IOLockFree(fSusLock); fSusLock = nullptr; }
    IOEthernetController::free();
}

extern "C" void opd2515_usbnet_dump_status(void) {
    Opd2515UsbNet *c = __atomic_load_n(&gUsbNetController, __ATOMIC_ACQUIRE);
    if (c) c->printStatus();
    else sm8845_usbcon_printf("[net] en1 (USB-C ECM) not started (state=%d)\r\n", opd2515_usbnet_state);
}

extern "C" void opd2515_usbnet_attach_after_ionet(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("usbnet", &enabled, sizeof(enabled)) || enabled == 0) {
        opd2515_usbnet_state = 0;
        return;
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        opd2515_usbnet_state = -2;
        return;
    }
    opd2515_usbnet_static_init();
    if (OSMetaClass::postModLoad(handle)) {
        opd2515_usbnet_state = -3;
        return;
    }
    Opd2515UsbNet *controller = OSTypeAlloc(Opd2515UsbNet);
    IOService *parent = IOService::getResourceService();
    bool attached = false;
    if (!controller || !controller->init(nullptr) || !parent) {
        opd2515_usbnet_state = -4;
    } else if (!(attached = controller->attach(parent))) {
        opd2515_usbnet_state = -5;
    } else if (!controller->start(parent)) {
        opd2515_usbnet_state = -6;
    } else {
        controller->registerService();
        controller->retain();
        opd2515_usbnet_state = 1;
    }
    if (opd2515_usbnet_state != 1) {
        if (attached) controller->detach(parent);
        IOLog("OPD2515-UsbNet: en1 not started (%d)\n", opd2515_usbnet_state);
        sm8845_usbcon_printf("[usbnet] en1 failed to start (%d)\r\n", opd2515_usbnet_state);
    }
    OSSafeReleaseNULL(controller);
}
