// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2515 idle-display ABI used by HwMon sysctls on iPadOS 27.
// SpringBoard + Opd2515Backlight27 own idle display blanking natively on iPadOS 27,
// so macOS daemon-driven idle requests are explicitly rejected with ENOTSUP.
#include <IOKit/IOLib.h>
#include <sys/errno.h>
#include <stdint.h>

#include "Opd2515IdleDisplay.h"

namespace {
// Mode is encoded in the low 2 bits of gIdleToken (opd_idle::nextModeToken),
// keeping mode and generation token atomically consistent across concurrent callers.
volatile uint64_t gIdleToken = opd_idle::kDefaultMode;
volatile uint32_t gIdleRejects = 0;
}

extern "C" uint32_t opd2515_idle_mode(void) {
    return static_cast<uint32_t>(__atomic_load_n(&gIdleToken, __ATOMIC_ACQUIRE) & 3u);
}

extern "C" void opd2515_idle_set_mode(uint32_t mode) {
    if (mode > 2u) return;
    uint64_t cur = __atomic_load_n(&gIdleToken, __ATOMIC_ACQUIRE);
    while (!__atomic_compare_exchange_n(&gIdleToken, &cur, opd_idle::nextModeToken(cur, mode),
                                        false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
}

extern "C" int opd2515_idle_enqueue(const opd_idle::Request *request) {
    if (!request || request->version != 1u || !request->seq || !request->ttlMs || request->ttlMs > 1000u) {
        __atomic_fetch_add(&gIdleRejects, 1u, __ATOMIC_RELAXED);
        return EINVAL;
    }
    // On iPadOS 27, SpringBoard drives display idle directly via Opd2515Backlight27.
    __atomic_fetch_add(&gIdleRejects, 1u, __ATOMIC_RELAXED);
    return ENOTSUP;
}

extern "C" void opd2515_idle_status(char *buf, uint32_t size) {
    if (!buf || !size) return;
    const uint64_t tok = __atomic_load_n(&gIdleToken, __ATOMIC_ACQUIRE);
    snprintf(buf, size, "mode=%u token=%llu ipados27-native rejects=%u",
             static_cast<uint32_t>(tok & 3u),
             static_cast<unsigned long long>(tok),
             __atomic_load_n(&gIdleRejects, __ATOMIC_RELAXED));
}
