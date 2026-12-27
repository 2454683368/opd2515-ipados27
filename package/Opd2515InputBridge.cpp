// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): iPadOS 27 Input Bridge.
//
// Bridges:
//   1. Goodix GT9966 20 MHz SPI HBP multi-touch (Opd2515TouchProbe.cpp) + OPPO Pencil 3
//      -> iPadOS 27 NativeHidInput (10-finger normalized 0..32767 + SpringBoard edge gestures)
//   2. Read-Only SPMI PMIC Arbiter v8.0 hardware buttons (Power, VolUp, VolDown)
//      -> iPadOS 27 NativeHidInput Consumer Report 2 (bit1=Power, bit2=VolUp, bit3=VolDown)
//
// Hardware facts verified on live OPD2515 (SM8845P):
//   - SPMI Arbiter v8.0: core=0x0c400000, chnl_map=0x0c403000, chnl_owner=0x0c42a000, obsrvr=0x0c4c0000
//   - Power Key  : PMK8550 SID 0 pon_hlos@1300 (PPID 0x013), INT_RT_STS(0x10) bit 7 (active HIGH)
//   - Volume Up  : PMK8550 SID 0 pon_hlos@1300 (PPID 0x013), INT_RT_STS(0x10) bit 6 (active HIGH)
//   - Volume Down: PM8550  SID 1 pinctrl@8800 gpio6 (PPID 0x18d), INT_RT_STS(0x10) bit 0 (active LOW)

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
// From NativeHidInput.cpp (iPadOS 27 HID digitizer + consumer button provider)
volatile uint32_t native_touch_seq = 0;
volatile uint32_t native_touch_count = 0;
volatile uint32_t native_touch_hid_reports = 0;
volatile int native_touch_xs[12] = {};
volatile int native_touch_ys[12] = {};
volatile int native_touch_ids[12] = {};

// From Opd2515TouchProbe.cpp (Goodix GT9966 HBP)
extern volatile uint32_t opd2515_touch_seq;
extern volatile uint32_t opd2515_touch_count;
extern volatile int32_t  opd2515_touch_x[10];
extern volatile int32_t  opd2515_touch_y[10];
extern volatile int32_t  opd2515_touch_id[10];
extern volatile uint32_t opd2515_touch_cancel_mask;
extern volatile uint32_t opd2515_touch_max_x;
extern volatile uint32_t opd2515_touch_max_y;
void opd2515_touch_set_sink(void (*sink)(void *), void *ctx);
void opd2515_touch_probe(void);
void native_hid_input_probe(void);
void opd2515_backlight_set_screen_off(int off);
volatile uint32_t native_legacy_panel_off = 0;
int opd2515_buttons_is_screen_off(void) {
    return __atomic_load_n(&native_legacy_panel_off, __ATOMIC_ACQUIRE);
}
volatile uint64_t opd2515_ui_touch_abs, opd2515_ui_hid_abs;
void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
}

namespace {

void (*volatile gNativeTouchSink)(void *) = nullptr;
void *volatile gNativeTouchCtx = nullptr;

void (*volatile gNativeButtonsSink)(void *, uint32_t) = nullptr;
void *volatile gNativeButtonsCtx = nullptr;

volatile uint32_t gStylusActive = 0;
volatile uint32_t gPenClickMode = 0;
volatile uint32_t gPenPalmMode = 1;
volatile uint32_t gBridgeStarted = 0;

inline int normCoord(int32_t px, uint32_t maxDim) {
    if (maxDim <= 1u) return 0;
    if (px < 0) px = 0;
    const int32_t hi = static_cast<int32_t>(maxDim - 1u);
    if (px > hi) px = hi;
    return static_cast<int>((static_cast<int64_t>(px) * 32767LL) / hi);
}

void publishTouchFrame(uint32_t n, const int *xs, const int *ys, const int *ids) {
    if (n > 10u) n = 10u;
    const uint32_t seq = native_touch_seq;
    native_touch_seq = seq + 1u;
    __asm__ volatile("dmb ish" ::: "memory");
    __atomic_store_n(&opd2515_ui_touch_abs, mach_absolute_time(), __ATOMIC_RELEASE);
    native_touch_count = n;
    for (uint32_t i = 0; i < n; ++i) {
        native_touch_xs[i] = xs[i];
        native_touch_ys[i] = ys[i];
        native_touch_ids[i] = ids[i];
    }
    __asm__ volatile("dmb ish" ::: "memory");
    native_touch_seq = seq + 2u;
    if (void (*sink)(void *) = __atomic_load_n(&gNativeTouchSink, __ATOMIC_ACQUIRE)) {
        sink(gNativeTouchCtx);
    }
}

void onGoodixTouchFrame(void *) {
    if (__atomic_load_n(&gStylusActive, __ATOMIC_ACQUIRE) != 0u) {
        return; // Stylus tip has priority while down
    }
    int xs[10], ys[10], ids[10];
    uint32_t count = 0;
    uint32_t cancelMask = 0;
    const uint32_t maxX = opd2515_touch_max_x ? opd2515_touch_max_x : 1680u;
    const uint32_t maxY = opd2515_touch_max_y ? opd2515_touch_max_y : 2520u;

    for (unsigned tries = 0; tries < 4u; ++tries) {
        const uint32_t s1 = opd2515_touch_seq;
        if (s1 & 1u) continue;
        __asm__ volatile("dmb ish" ::: "memory");
        uint32_t n = opd2515_touch_count;
        if (n > 10u) n = 10u;
        cancelMask = opd2515_touch_cancel_mask;
        uint32_t out = 0;
        for (uint32_t i = 0; i < n; ++i) {
            const int32_t id = opd2515_touch_id[i];
            if (id >= 0 && id < 32 && (cancelMask & (1u << id)) != 0u) continue;
            ids[out] = static_cast<int>(id & 0xff);
            xs[out] = normCoord(opd2515_touch_x[i], maxX);
            ys[out] = normCoord(opd2515_touch_y[i], maxY);
            ++out;
        }
        __asm__ volatile("dmb ish" ::: "memory");
        if (opd2515_touch_seq == s1) {
            count = out;
            publishTouchFrame(count, xs, ys, ids);
            return;
        }
    }
}

// ---- Read-only SPMI PMIC Arbiter v8.0 hardware button poller ----
constexpr uint64_t kSpmiCorePhys   = 0x0c400000ULL;
constexpr uint64_t kSpmiMapPhys    = 0x0c403000ULL;
constexpr uint64_t kSpmiOwnerPhys  = 0x0c42a000ULL;
constexpr uint64_t kSpmiObsPhys    = 0x0c4c0000ULL;
constexpr uint32_t kPonPpid        = 0x013u; // SID 0 PMK8550 pon_hlos@1300
constexpr uint32_t kVolDownPpid    = 0x18du; // SID 1 PM8550 pinctrl@8800 gpio6
constexpr uint32_t kObsStrideV8    = 0x20u;
constexpr uint8_t  kRegIntRtSts    = 0x10u;
constexpr uint8_t  kBitPower       = 1u << 7;
constexpr uint8_t  kBitResin       = 1u << 6;
constexpr uint8_t  kBitGpio        = 1u << 0;

__attribute__((noinline))
uint32_t mmioRd32(volatile uint8_t *base, uint64_t off) {
    uint32_t v = 0;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(base) + static_cast<uintptr_t>(off);
    __asm__ volatile("ldr %w0, [%1]\n\tdsb ld" : "=r"(v) : "r"(addr) : "memory");
    return v;
}

__attribute__((noinline))
void mmioWr32(volatile uint8_t *base, uint64_t off, uint32_t v) {
    const uintptr_t addr = reinterpret_cast<uintptr_t>(base) + static_cast<uintptr_t>(off);
    __asm__ volatile("dsb st\n\tstr %w0, [%1]\n\tdsb sy" : : "r"(v), "r"(addr) : "memory");
}

bool spmiObsRead8(volatile uint8_t *obs, uint32_t apid, uint8_t reg, uint8_t &out) {
    const uint64_t base = static_cast<uint64_t>(apid) * kObsStrideV8;
    const uint32_t cmd = (1u << 27) | (static_cast<uint32_t>(reg) << 4); // OP_EXT_READL, 1 byte
    mmioWr32(obs, base + 0x00u, cmd);
    for (unsigned i = 0; i < 200u; ++i) {
        const uint32_t st = mmioRd32(obs, base + 0x08u);
        if (st & 1u) {
            if (st & 0x0eu) return false;
            out = static_cast<uint8_t>(mmioRd32(obs, base + 0x18u) & 0xffu);
            return true;
        }
        IODelay(5);
    }
    return false;
}

void spmiButtonPollThread(void *, wait_result_t) {
    IODeviceMemory *mCore = IODeviceMemory::withRange(kSpmiCorePhys, 0x3000ULL);
    IODeviceMemory *mMap  = IODeviceMemory::withRange(kSpmiMapPhys,  0x8000ULL);
    IODeviceMemory *mOwner = IODeviceMemory::withRange(kSpmiOwnerPhys, 0x8000ULL);
    IOMemoryMap *ownerMap = mOwner ? mOwner->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(mOwner);
    IODeviceMemory *mObs  = IODeviceMemory::withRange(kSpmiObsPhys,  0x40000ULL);
    IOMemoryMap *coreMap = mCore ? mCore->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    IOMemoryMap *mapMap  = mMap  ? mMap->map(kIOMapAnywhere | kIOMapInhibitCache)  : nullptr;
    IOMemoryMap *obsMap  = mObs  ? mObs->map(kIOMapAnywhere | kIOMapInhibitCache)  : nullptr;
    OSSafeReleaseNULL(mCore);
    OSSafeReleaseNULL(mMap);
    OSSafeReleaseNULL(mObs);
    if (!coreMap || !mapMap || !obsMap || !ownerMap) {
        OSSafeReleaseNULL(ownerMap);
        OSSafeReleaseNULL(coreMap); OSSafeReleaseNULL(mapMap); OSSafeReleaseNULL(obsMap);
        return;
    }

    auto *owner = reinterpret_cast<volatile uint8_t *>(ownerMap->getVirtualAddress());
    auto *core = reinterpret_cast<volatile uint8_t *>(coreMap->getVirtualAddress());
    auto *cmap = reinterpret_cast<volatile uint8_t *>(mapMap->getVirtualAddress());
    auto *obs  = reinterpret_cast<volatile uint8_t *>(obsMap->getVirtualAddress());
    const uint32_t ver = mmioRd32(core, 0x00u);
    const uint32_t feat = mmioRd32(core, 0x04u);
    const bool v8 = ((ver >> 28) & 0xfu) >= 8u;
    uint32_t maxApids = v8 ? (feat & 0x1fffu) : (feat & 0x7ffu);
    if (maxApids == 0u || maxApids > 4096u) maxApids = 2048u;
    int ponApid = -1, volDnApid = -1;
    for (uint32_t apid = 0; apid < maxApids; ++apid) {
        const uint32_t entry = mmioRd32(cmap, static_cast<uint64_t>(apid) * 4u);
        if (entry == 0u || entry == 0xffffffffu) continue;
        const uint32_t ppid = v8 ? (entry & 0xfffu) : ((entry >> 8) & 0xfffu);
        if (ppid != kPonPpid && ppid != kVolDownPpid) continue;
        const uint32_t ee = mmioRd32(owner, apid * 4u) & 7u;
        const bool irqOwn = v8 ? (entry >> 31) != 0 : (entry & (1u << 24)) != 0;
        int &selected = ppid == kPonPpid ? ponApid : volDnApid;
        if (selected < 0 || ee == 0u || irqOwn) selected = static_cast<int>(apid);
    }
    ownerMap->release();
    coreMap->release();
    mapMap->release();
    IOLog("OPD2515-BTN: SPMI ver=0x%08x v8=%u maxApids=%u ponApid=%d volDnApid=%d\n",
          ver, v8 ? 1u : 0u, maxApids, ponApid, volDnApid);
    if (ponApid < 0 && volDnApid < 0) {
        obsMap->release();
        return;
    }

    uint32_t prevMask = 0;
    uint64_t pressedAt = 0;
    bool longPress = false;
    for (;;) {
        // Failed observer reads are not button releases.
        uint32_t mask = prevMask;
        uint8_t sts = 0;
        if (ponApid >= 0 && spmiObsRead8(obs, static_cast<uint32_t>(ponApid), kRegIntRtSts, sts)) {
            mask &= ~6u;
            if (sts & kBitPower) mask |= (1u << 1); // Consumer Power
            if (sts & kBitResin) mask |= (1u << 2); // Consumer Volume Increment
        }
        if (volDnApid >= 0 && spmiObsRead8(obs, static_cast<uint32_t>(volDnApid), kRegIntRtSts, sts)) {
            mask &= ~8u;
            if ((sts & kBitGpio) == 0u) mask |= (1u << 3); // Active LOW -> Consumer Volume Decrement
        }
        const uint64_t now = mach_absolute_time();
        if ((mask & 2u) && !(prevMask & 2u)) {
            pressedAt = now;
            longPress = false;
        }
        if (prevMask & 2u) {
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(now - pressedAt, &ns);
            if (ns >= 600000000ULL) longPress = true;
            if (!(mask & 2u) && !longPress)
                opd2515_backlight_set_screen_off(!opd2515_buttons_is_screen_off());
        }
        // Forward both edges unchanged, including a shutdown hold and volume chords.
        if (mask != prevMask) {
            __atomic_store_n(&opd2515_ui_hid_abs, now, __ATOMIC_RELEASE);
            prevMask = mask;
            if (void (*sink)(void *, uint32_t) = __atomic_load_n(&gNativeButtonsSink, __ATOMIC_ACQUIRE)) {
                sink(gNativeButtonsCtx, mask);
            }
        }
        IOSleep(15);
    }
}

} // namespace

extern "C" {

void native_touch_set_sink(void (*sink)(void *), void *ctx) {
    gNativeTouchCtx = ctx;
    __atomic_store_n(&gNativeTouchSink, sink, __ATOMIC_RELEASE);
}

void native_buttons_set_sink(void (*sink)(void *, uint32_t), void *ctx) {
    gNativeButtonsCtx = ctx;
    __atomic_store_n(&gNativeButtonsSink, sink, __ATOMIC_RELEASE);
}

void opd2515_input_bridge_start(void) {
    if (__atomic_exchange_n(&gBridgeStarted, 1u, __ATOMIC_ACQ_REL) != 0u) return;
    opd2515_touch_set_sink(&onGoodixTouchFrame, nullptr);
    native_hid_input_probe();
    opd2515_touch_probe();
    unsigned buttons = 0;
    if (PE_parse_boot_argn("buttons", &buttons, sizeof(buttons)) && buttons != 0u) {
        thread_t th = nullptr;
        if (kernel_thread_start(spmiButtonPollThread, nullptr, &th) == KERN_SUCCESS) {
            thread_deallocate(th);
        }
    }
}

// Forward OPPO Pencil 3 stylus tip events directly into iPadOS 27 touch digitizer reports
__attribute__((visibility("hidden")))
void opd2515_touch_hid_stylus(uint8_t flags, uint16_t x, uint16_t y,
                              uint16_t /*pressure*/, int8_t /*tiltX*/, int8_t /*tiltY*/,
                              uint64_t /*captureAbs*/) {
    const bool tipDown = (flags & 1u) != 0u;
    const uint32_t maxX = opd2515_touch_max_x ? opd2515_touch_max_x : 1680u;
    const uint32_t maxY = opd2515_touch_max_y ? opd2515_touch_max_y : 2520u;
    if (tipDown) {
        __atomic_store_n(&gStylusActive, 1u, __ATOMIC_RELEASE);
        int nx = normCoord(static_cast<int32_t>(x), maxX);
        int ny = normCoord(static_cast<int32_t>(y), maxY);
        int id = 11;
        publishTouchFrame(1u, &nx, &ny, &id);
    } else if (__atomic_exchange_n(&gStylusActive, 0u, __ATOMIC_ACQ_REL) != 0u) {
        int zero = 0;
        publishTouchFrame(0u, &zero, &zero, &zero);
    }
}

// Clean stubs for macOS-only trackpad/injector hooks called by Opd2515TouchProbe.cpp
void opd2515_touch_hid_start(void) {}
void opd2515_touch_hid_set_mode(uint32_t) {}
uint32_t opd2515_touch_hid_get_mode(void) { return 1u; }
void opd2515_touch_hid_tick(void) {}
void opd2515_touch_hid_print_status(void) {
    sm8845_usbcon_printf("[hid-bridge] iPadOS 27 native touch active, reports=%u\r\n", native_touch_hid_reports);
}
void opd2515_touch_hid_print_gesture_status(void) {}
void opd2515_touch_hid_get_kbd_perf(uint32_t *p50Us, uint32_t *p95Us, uint32_t *cnt) {
    if (p50Us) *p50Us = 0u;
    if (p95Us) *p95Us = 0u;
    if (cnt) *cnt = 0u;
}
void opd2515_touch_hid_sim_gesture(uint32_t) {}
void opd2515_touch_hid_dump_ioreg(void) {}
void opd2515_touch_hid_sync_uuid(void) {}
void opd2515_touch_hid_inject_tap(int32_t, int32_t) {}
void opd2515_touch_hid_inject_move(int32_t, int32_t) {}
void opd2515_touch_hid_inject_dblclick(int32_t, int32_t) {}
void opd2515_touch_hid_inject_rclick(int32_t, int32_t) {}
void opd2515_touch_hid_inject_drag(int32_t, int32_t, int32_t, int32_t, uint32_t) {}
void opd2515_touch_hid_inject_drag2(int32_t, int32_t, int32_t, int32_t, uint32_t) {}
void opd2515_touch_hid_inject_pinch(int32_t, int32_t, int32_t, int32_t, uint32_t) {}
void opd2515_touch_hid_inject_hold(int32_t, int32_t, uint32_t) {}
void opd2515_touch_hid_inject_scroll(int32_t, int32_t, int32_t, uint32_t, uint32_t) {}
void opd2515_touch_hid_inject_frame(uint32_t, uint32_t, const int32_t *, const int32_t *, const int32_t *) {}
void opd2515_touch_hid_inject_multi(uint32_t, uint32_t, uint32_t, const int32_t *,
                                    const int32_t *, const int32_t *, const int32_t *, const int32_t *) {}
__attribute__((visibility("hidden"))) void opd2515_touch_hid_set_pen_click(uint32_t m) { gPenClickMode = m; }
__attribute__((visibility("hidden"))) uint32_t opd2515_touch_hid_get_pen_click(void) { return gPenClickMode; }
__attribute__((visibility("hidden"))) void opd2515_touch_hid_set_pen_palm(uint32_t m) { gPenPalmMode = m; }
__attribute__((visibility("hidden"))) uint32_t opd2515_touch_hid_get_pen_palm(void) { return gPenPalmMode; }

} // extern "C"
