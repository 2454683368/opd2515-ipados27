// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2515 idle-display ABI used by HwMon sysctls. Kernel objects currently
// export PSCI/CPU idle helpers, but not this display-idle request path.
#include <IOKit/IOLib.h>
#include <stdint.h>
#include <string.h>

#include "Opd2515IdleDisplay.h"

namespace {
uint32_t gIdleMode = opd_idle::kDefaultMode;
uint64_t gIdleToken = 0;
opd_idle::Request gIdleLast = {};
int gIdleLastRc = 0;
}

extern "C" uint32_t opd2515_idle_mode(void) {
    return __atomic_load_n(&gIdleMode, __ATOMIC_ACQUIRE);
}

extern "C" void opd2515_idle_set_mode(uint32_t mode) {
    if (mode > 2u) return;
    const uint64_t previous = __atomic_load_n(&gIdleToken, __ATOMIC_ACQUIRE);
    __atomic_store_n(&gIdleToken, opd_idle::nextModeToken(previous, mode), __ATOMIC_RELEASE);
    __atomic_store_n(&gIdleMode, mode, __ATOMIC_RELEASE);
}

extern "C" int opd2515_idle_enqueue(const opd_idle::Request *request) {
    if (!request || request->version != 1u || !request->seq || !request->ttlMs || request->ttlMs > 1000u) {
        gIdleLastRc = -1;
        return -1;
    }
    if (__atomic_load_n(&gIdleMode, __ATOMIC_ACQUIRE) != 2u) {
        gIdleLastRc = -1;
        return -1;
    }
    gIdleLast = *request;
    gIdleLastRc = 0;
    return 0;
}

extern "C" void opd2515_idle_status(char *buf, uint32_t size) {
    if (!buf || !size) return;
    snprintf(buf, size, "mode=%u token=%llu seq=%llu ttl=%u rc=%d",
             __atomic_load_n(&gIdleMode, __ATOMIC_ACQUIRE),
             static_cast<unsigned long long>(__atomic_load_n(&gIdleToken, __ATOMIC_ACQUIRE)),
             static_cast<unsigned long long>(gIdleLast.seq),
             gIdleLast.ttlMs, gIdleLastRc);
}
