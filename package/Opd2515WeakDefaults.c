// SPDX-License-Identifier: BSD-2-Clause-Patent
// Static definitions for providers absent from the OPD2515 Wave 3 archive.
// Remove each fallback when linking its provider.
#include "Opd2515Dp.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wmissing-prototypes"
#pragma clang diagnostic ignored "-Wmissing-variable-declarations"

#define OPD_FALLBACK __attribute__((visibility("hidden")))

// Optional ArmCpu sleep/idle controls
OPD_FALLBACK int armcpu_psci_idle_control(int set, int value) { return -1; }
OPD_FALLBACK volatile uint32_t armcpu_sleep_deep[8];
OPD_FALLBACK int armcpu_sleep_psci_control(int set, uint32_t value) { return -1; }

// Optional BootLatencyTrace hooks
OPD_FALLBACK void boot_latency_fault_drain(void) {}
OPD_FALLBACK void boot_latency_pmu(int pid, uint64_t tid, uint64_t abs_t, uint32_t cpu, uint32_t switches, uint32_t status, const uint32_t counts[2]) {}
OPD_FALLBACK void boot_latency_record(uint32_t kind, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {}
OPD_FALLBACK void boot_latency_sb_target(uint64_t tid) {}
OPD_FALLBACK uint32_t boot_latency_snapshot(void *out, uint32_t bytes) { return 0; }
OPD_FALLBACK void boot_latency_start(void) {}
OPD_FALLBACK int boot_latency_enabled(void) { return 0; }
OPD_FALLBACK void boot_latency_waiter(int pid, uint64_t tid, unsigned state, uint64_t wait, unsigned switches, int peer, unsigned peer_code, unsigned error, const uint64_t frames[12], const uint64_t kernel[12]) {}

// Optional 4K code-signing cache telemetry (multi-line weak_import in BootLog.c)
OPD_FALLBACK uint64_t cs_native4k_chunk_ticks;
OPD_FALLBACK uint64_t cs_native4k_digest_bytes[2];
OPD_FALLBACK uint64_t cs_native4k_digest_cpu[2];
OPD_FALLBACK uint64_t cs_native4k_digest_wall[2];
OPD_FALLBACK uint64_t cs_native4k_record_ticks;

// Optional boot-payload-release hook in NativeRamBlock
OPD_FALLBACK bool ml_static_mfree_prepare(uintptr_t addr, size_t size) { return false; }

// Optional Adreno/GPU trace & DCVS telemetry
struct bo_trace;
OPD_FALLBACK void (*native_adreno_bo_hook)(const struct bo_trace *);
OPD_FALLBACK volatile uint64_t (*native_adreno_tl)[8];
OPD_FALLBACK volatile uint32_t native_adreno_tl_cap;
OPD_FALLBACK volatile uint32_t native_gpu_dcvs_extra[8];
OPD_FALLBACK volatile uint32_t native_gpu_ifpc[12];
OPD_FALLBACK volatile uint32_t native_gpu_llcc[16];
OPD_FALLBACK uint64_t native_gpu_role_thread(uint32_t pid, uint32_t role) { return 0; }
OPD_FALLBACK int native_gpu_trace_enabled(void) { return 0; }
OPD_FALLBACK void native_gpu_trace_record(uint32_t event, uint32_t pid, const uint64_t *values, uint32_t count) {}
OPD_FALLBACK uint32_t native_gpu_trace_snapshot(void *out, uint32_t bytes) { return 0; }

// Optional SoftwareAES / FairPlay / VMM-hide counters
OPD_FALLBACK volatile uint32_t native_aes_fairplay_key_uses;
OPD_FALLBACK volatile uint32_t native_aes_last_unsupported_selector;
OPD_FALLBACK volatile uint32_t native_aes_nonce_key_uses;
OPD_FALLBACK volatile uint32_t native_aes_registered;
OPD_FALLBACK volatile uint32_t native_aes_unsupported_key;
OPD_FALLBACK volatile uint32_t native_vmm_hide_hits;

// Optional backlight / panel / display standby hooks
OPD_FALLBACK volatile uint32_t native_backlight_bl_en[6];
OPD_FALLBACK int sheng_display_standby_control(int set, int value) { return -1; }
OPD_FALLBACK int sheng_display_standby_diag_row(unsigned idx, char *buf, size_t cap) { return -1; }
OPD_FALLBACK int sheng_panel_power_control(int set, int value) { return -1; }
OPD_FALLBACK int sheng_panel_power_stats(uint32_t out[8]) { return -1; }

// Optional CPUFreq / idle / PMU hooks
struct cpufreq_rec;
OPD_FALLBACK volatile uint32_t native_cpufreq_count;
OPD_FALLBACK struct cpufreq_rec *native_cpufreq_ring;
OPD_FALLBACK int sheng_cpufreq_bright_save_control(int set, int value) { return -1; }
OPD_FALLBACK size_t sheng_cpufreq_lut_snapshot_copy(void *out, size_t cap) { return 0; }
OPD_FALLBACK int sheng_cpufreq_panel_off_park_control(int set, int value) { return -1; }
OPD_FALLBACK size_t sheng_cpufreq_snapshot_text(char *out, size_t cap) { return 0; }
OPD_FALLBACK volatile uint32_t sheng_idle_disallowed[8];
OPD_FALLBACK volatile uint32_t sheng_idle_enter[8];
OPD_FALLBACK bool (*sheng_pmu_fixup)(void *);

// Optional touch hooks
struct touch_trace_row;
OPD_FALLBACK volatile int native_touch_error;
OPD_FALLBACK volatile uint32_t native_touch_frames;
OPD_FALLBACK volatile uint32_t native_touch_stage_done;
OPD_FALLBACK volatile uint32_t native_touch_wake_diag[6];
OPD_FALLBACK const struct touch_trace_row *sheng_touch_trace_freeze(uint32_t *count) { return 0; }

// Optional Wi-Fi / AWDL / power policy / keyboard / LED / battery hooks
OPD_FALLBACK volatile uint32_t native_wifi_aspm[6];
OPD_FALLBACK int nw_awdl_diag_rxcfg(int set, int value) { return -1; }
OPD_FALLBACK int sheng_wifi_aspm_control(int set, int value) { return -1; }
OPD_FALLBACK volatile uint32_t sheng_wifi_sleep_off_enabled;
OPD_FALLBACK volatile uint32_t sheng_wifi_sleep_stats[6];
OPD_FALLBACK void sheng_battery_charge_limit_refresh(void) {}
OPD_FALLBACK volatile uint32_t sheng_charge_limit_pct;
OPD_FALLBACK void sheng_kb_backlight_apply(uint32_t level) {}
OPD_FALLBACK volatile uint32_t sheng_kb_backlight_level;
OPD_FALLBACK volatile uint32_t sheng_led_mode;
OPD_FALLBACK void sheng_led_refresh(void) {}
OPD_FALLBACK volatile uint32_t sheng_pm_settings_mask;
OPD_FALLBACK volatile uint32_t sheng_power_mode;
OPD_FALLBACK void sheng_power_policy_set_mode(uint32_t mode, int from_userspace) {}
OPD_FALLBACK volatile int32_t sheng_power_policy_stats[4];
OPD_FALLBACK volatile uint32_t sheng_system_sleeping;

// Optional VideoToolbox paravirt telemetry (multi-line weak_import in BootLog.c)
OPD_FALLBACK volatile uint32_t vt_host_error_stage;
OPD_FALLBACK volatile uint32_t vt_host_errors;
OPD_FALLBACK volatile uint32_t vt_host_frames_dropped;
OPD_FALLBACK volatile uint32_t vt_host_frames_in;
OPD_FALLBACK volatile uint32_t vt_host_frames_out;
OPD_FALLBACK volatile uint32_t vt_host_sessions;
OPD_FALLBACK volatile uint32_t vt_paravirt_messages;
OPD_FALLBACK volatile uint32_t vt_paravirt_opens;
OPD_FALLBACK volatile uint32_t vt_paravirt_refused;
OPD_FALLBACK volatile uint32_t vt_paravirt_stage;

// The DPU owns dpout. No external sink, cold restore, sleep governor,
// crash exporter, thermal sensors or AOP mailbox is present in Wave 3.
OPD_FALLBACK bool opd2515_dp_get_link(struct Opd2515DpLink *out) { return false; }
OPD_FALLBACK bool opd2515_dp_is_idle(void) { return true; }
OPD_FALLBACK bool opd2515_dp_rest(void) { return true; }
OPD_FALLBACK int opd2515_dp_set_mode(uint32_t index) { return -1; }
OPD_FALLBACK void opd2515_dp_stream(bool on) {}
OPD_FALLBACK int opd2515_dispcold_save(void) { return -1; }
OPD_FALLBACK int opd2515_dispcold_restore(void) { return -1; }
OPD_FALLBACK int opd2515_buttons_is_sleep_paced(void) { return 0; }
OPD_FALLBACK uint32_t opd2515_quiet_delay_ms(uint32_t mult) { return 0; }
OPD_FALLBACK int opd2515_sleep_has_watchdog(void) { return 0; }
OPD_FALLBACK int opd2515_dump_ws_crash(int force) { return -1; }
OPD_FALLBACK int opd2515_qmp_send(const char *msg) { return -1; }
OPD_FALLBACK int opd2515_power_saver_on(void) { return 0; }
OPD_FALLBACK uint32_t opd2515_thermal_get_profile_gen(void) { return 0; }
OPD_FALLBACK int32_t opd2515_thermal_get_gpu_deci(void) { return -1000; } // kTsensInvalidDeciC
OPD_FALLBACK void opd2515_thermal_get_gpu_policy(uint8_t *pressure, int32_t *passive,
                                      int32_t *cool, const uint32_t **caps) {
    // Use the existing highest pressure cap while sensor readings are unavailable.
    if (pressure) *pressure = 3;
    if (passive) *passive = 1050;
    if (cool) *cool = 1000;
    if (caps) *caps = NULL;
}

#undef OPD_FALLBACK
