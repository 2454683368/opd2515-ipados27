// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): iPadOS 27 (24A446) direct BSD ifnet & IO80211
// registry bridge for WCN7750 SNOC Wi-Fi (`en0`) and software AWDL (`awdl0`).
//
// iPadOS 27 does not ship macOS IONetworkingFamily/IOEthernetController; instead,
// matching UniXNU-sheng/liuqin, we allocate BSD Ethernet/Wi-Fi ifnets directly
// via ifnet_allocate_extended() + bpf_attach() and publish late-registered
// IONetworkStack / IO80211Controller / IO80211Interface IOKit entries so iPadOS 27
// wifid, configd, Settings Wi-Fi, and AirDrop discover `en0` and `awdl0` natively.
//
// Build rule: compiled with __mod_init_func stripped; static init runs lazily via
// OSMetaClass::preModLoad / postModLoad inside opd2515_wifi_ifnet27_static_init().
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSerialize.h>
#include <mach/kmod.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <net/if_ether.h>
#include <net/if_media.h>
#include <net/if_types.h>
#include <net/kpi_interface.h>
extern "C" {
#include <net/bpf.h>
}
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/kern_event.h>
#include <sys/kpi_mbuf.h>
#include <sys/sockio.h>
#include <stdint.h>
#include <string.h>

#ifndef IFEF_AWDL
#define IFEF_AWDL 0x20000000u
#endif

#include "Opd2515Wifi.h"
#include "Opd2515WifiAwdlBridge.h"

extern kmod_info_t g_kernel_kmod_info;

extern "C" {
void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
void opd2515_wifi_get_mac(uint8_t out[6]);
int  opd2515_wifi_kev_post(struct kev_msg *msg) __asm__("_kev_post_msg");
void opd2515_wifi_ifnet27_ctors(void) __asm__("__GLOBAL__sub_I_Opd2515WifiIfnet27.cpp");
void opd2515_wifi_ifnet27_static_init(void);
}

class IO80211Controller : public IOService {
    OSDeclareDefaultStructors(IO80211Controller)
};
OSDefineMetaClassAndStructors(IO80211Controller, IOService)

class IONetworkInterface : public IOService {
    OSDeclareDefaultStructors(IONetworkInterface)
};
OSDefineMetaClassAndStructors(IONetworkInterface, IOService)

class IO80211Interface : public IONetworkInterface {
    OSDeclareDefaultStructors(IO80211Interface)
public:
    IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **) override {
        return kIOReturnUnsupported;
    }
};
OSDefineMetaClassAndStructors(IO80211Interface, IONetworkInterface)

class IONetworkStackUserClient : public IOUserClient {
    OSDeclareDefaultStructors(IONetworkStackUserClient)
public:
    IOReturn setProperties(OSObject *) override {
        return kIOReturnSuccess;
    }
    IOReturn clientClose() override {
        terminate();
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(IONetworkStackUserClient, IOUserClient)

class IONetworkStack : public IOService {
    OSDeclareDefaultStructors(IONetworkStack)
public:
    IOReturn newUserClient(task_t task, void *security, UInt32 type, OSDictionary *, IOUserClient **handler) override {
        IONetworkStackUserClient *client = OSTypeAlloc(IONetworkStackUserClient);
        if (!client || !client->initWithTask(task, security, type)) {
            OSSafeReleaseNULL(client);
            return kIOReturnNoMemory;
        }
        if (!client->attach(this)) {
            client->release();
            return kIOReturnError;
        }
        if (!client->start(this)) {
            client->detach(this);
            client->release();
            return kIOReturnError;
        }
        *handler = client;
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(IONetworkStack, IOService)

namespace {

using OutputFn    = int (*)(void *mbuf);
using IoctlFn     = int (*)(unsigned long cmd, void *data);
using KernelReqFn = int (*)(unsigned long cmd, void *req, void *buf, uint32_t cap);

struct If27State {
    ifnet_t     ifp = nullptr;
    uint8_t     mac[6] = {};
    bool        macValid = false;
    bool        attached = false;
    bool        published = false;
    volatile uint32_t linkUp = 0u;
    OutputFn    output = nullptr;
    IoctlFn     ioctl = nullptr;
    KernelReqFn kreq = nullptr;
};

If27State gWifi;
If27State gAwdl;
IO80211Controller *gController = nullptr;
volatile uint32_t gMetaRegistered = 0;

void deriveUniqueMac(uint8_t out[6], uint64_t salt) {
    static const uint8_t kFallback[6] = { 0x02u, 0x25u, 0x15u, 0x77u, 0x50u, 0x01u };
    memcpy(out, kFallback, 6u);
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    OSData *id = chosen ? OSDynamicCast(OSData, chosen->getProperty("unique-chip-id")) : nullptr;
    if (id && id->getLength() >= 8u) {
        uint64_t ecid = 0;
        memcpy(&ecid, id->getBytesNoCopy(), 8u);
        if (ecid != 0ULL) {
            uint64_t h = ecid ^ salt;
            h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
            h = (h ^ (h >> 27)) * 0x94d049bb133111ebULL;
            h = h ^ (h >> 31);
            out[0] = static_cast<uint8_t>((h & 0xFEu) | 0x02u);
            out[1] = static_cast<uint8_t>((h >> 8) & 0xFFu);
            out[2] = static_cast<uint8_t>((h >> 16) & 0xFFu);
            out[3] = static_cast<uint8_t>((h >> 24) & 0xFFu);
            out[4] = static_cast<uint8_t>((h >> 32) & 0xFFu);
            out[5] = static_cast<uint8_t>((h >> 40) & 0xFFu);
        }
    }
    if (chosen) chosen->release();
}

void ensureWifiMac() {
    if (gWifi.macValid) return;
    uint8_t fwMac[6] = {};
    opd2515_wifi_get_mac(fwMac);
    bool nonZero = false;
    for (unsigned i = 0; i < 6u; ++i) {
        if (fwMac[i] != 0u) { nonZero = true; break; }
    }
    if (nonZero) {
        memcpy(gWifi.mac, fwMac, 6u);
    } else {
        deriveUniqueMac(gWifi.mac, 0x574946494d414331ULL);
    }
    gWifi.macValid = true;
}

void ensureAwdlMac() {
    if (gAwdl.macValid) return;
    ensureWifiMac();
    memcpy(gAwdl.mac, gWifi.mac, 6u);
    gAwdl.mac[0] = static_cast<uint8_t>((gAwdl.mac[0] | 0x02u) & 0xFEu);
    gAwdl.mac[5] ^= 0x01u;
    gAwdl.macValid = true;
}

void ifEventStub(ifnet_t, const struct kev_msg *) {}

errno_t wifiIfOutput(ifnet_t, mbuf_t m) {
    OutputFn fn = __atomic_load_n(&gWifi.output, __ATOMIC_ACQUIRE);
    if (!fn) {
        if (m) mbuf_freem(m);
        return ENETDOWN;
    }
    return fn(m);
}

void postDlLinkEvent(const char *ifName, uint32_t unit, bool up) {
    struct net_event_data payload;
    memset(&payload, 0, sizeof(payload));
    payload.if_family = IFNET_FAMILY_ETHERNET;
    payload.if_unit = unit;
    strlcpy(payload.if_name, ifName, sizeof(payload.if_name));
    struct kev_msg msg;
    memset(&msg, 0, sizeof(msg));
    msg.vendor_code = KEV_VENDOR_APPLE;
    msg.kev_class = KEV_NETWORK_CLASS;
    msg.kev_subclass = KEV_DL_SUBCLASS;
    msg.event_code = up ? KEV_DL_LINK_ON : KEV_DL_LINK_OFF;
    msg.dv[0].data_length = sizeof(payload);
    msg.dv[0].data_ptr = &payload;
    (void)opd2515_wifi_kev_post(&msg);
}

errno_t wifiIfIoctl(ifnet_t, unsigned long cmd, void *data) {
    IoctlFn fn = __atomic_load_n(&gWifi.ioctl, __ATOMIC_ACQUIRE);
    if (fn) {
        const int rc = fn(cmd, data);
        if (rc != EOPNOTSUPP) return rc;
    }
    switch (cmd) {
    case SIOCGIFMEDIA: {
        if (!data) return EINVAL;
        auto *m = static_cast<struct ifmediareq *>(data);
        const bool up = __atomic_load_n(&gWifi.linkUp, __ATOMIC_ACQUIRE) != 0u;
        m->ifm_current = IFM_IEEE80211 | IFM_AUTO;
        m->ifm_mask = 0;
        m->ifm_status = IFM_AVALID | (up ? IFM_ACTIVE : 0);
        m->ifm_active = IFM_IEEE80211 | IFM_AUTO;
        m->ifm_count = 1;
        return 0;
    }
    case SIOCSIFFLAGS:
    case SIOCSIFMTU:
    case SIOCADDMULTI:
    case SIOCDELMULTI:
    case SIOCSIFADDR:
    case SIOCSIFMEDIA:
        return 0;
    default:
        return EOPNOTSUPP;
    }
}

errno_t awdlIfOutput(ifnet_t, mbuf_t m) {
    OutputFn fn = __atomic_load_n(&gAwdl.output, __ATOMIC_ACQUIRE);
    if (!fn) {
        if (m) mbuf_freem(m);
        return ENETDOWN;
    }
    return fn(m);
}

errno_t awdlIfIoctl(ifnet_t, unsigned long cmd, void *data) {
    IoctlFn fn = __atomic_load_n(&gAwdl.ioctl, __ATOMIC_ACQUIRE);
    if (fn) {
        const int rc = fn(cmd, data);
        if (rc != EOPNOTSUPP) return rc;
    }
    switch (cmd) {
    case SIOCGIFMEDIA: {
        if (!data) return EINVAL;
        auto *m = static_cast<struct ifmediareq *>(data);
        const bool up = __atomic_load_n(&gAwdl.linkUp, __ATOMIC_ACQUIRE) != 0u;
        m->ifm_current = IFM_IEEE80211 | IFM_AUTO;
        m->ifm_mask = 0;
        m->ifm_status = IFM_AVALID | (up ? IFM_ACTIVE : 0);
        m->ifm_active = IFM_IEEE80211 | IFM_AUTO;
        m->ifm_count = 1;
        return 0;
    }
    case SIOCSIFFLAGS:
    case SIOCSIFMTU:
    case SIOCADDMULTI:
    case SIOCDELMULTI:
    case SIOCSIFADDR:
    case SIOCSIFMEDIA:
        return 0;
    default:
        return EOPNOTSUPP;
    }
}

IOService *publishChild(IOService *svc, IOService *provider, const char *name) {
    if (!svc || !provider || !svc->attach(provider)) {
        OSSafeReleaseNULL(svc);
        return nullptr;
    }
    svc->setName(name);
    if (!svc->start(provider)) {
        svc->detach(provider);
        svc->release();
        return nullptr;
    }
    svc->registerService();
    return svc;
}

void publishWifiRegistry() {
    if (gWifi.published) return;
    opd2515_wifi_ifnet27_static_init();
    IOService *platform = IOService::getPlatform();
    if (!platform) return;

    if (IONetworkStack *stack = OSTypeAlloc(IONetworkStack)) {
        if (!stack->init()) {
            stack->release();
        } else if (publishChild(stack, platform, "IONetworkStack")) {
            stack->release();
        }
        // publishChild() already releases stack on failure.
    }

    IO80211Controller *ctrl = OSTypeAlloc(IO80211Controller);
    IO80211Interface *wlan = OSTypeAlloc(IO80211Interface);
    if (!ctrl || !wlan || !ctrl->init() || !wlan->init()) {
        OSSafeReleaseNULL(ctrl);
        OSSafeReleaseNULL(wlan);
        return;
    }
    if (OSData *macData = OSData::withBytes(gWifi.mac, 6u)) {
        ctrl->setProperty("IOMACAddress", macData);
        macData->release();
    }
    ctrl->setProperty("IOBuiltin", true);
    ctrl = static_cast<IO80211Controller *>(publishChild(ctrl, platform, "Opd2515WLANController"));
    if (!ctrl) {
        wlan->release();
        return;
    }
    wlan->setProperty("IOInterfaceName", "en0");
    wlan->setProperty("BSD Name", "en0");
    wlan->setProperty("IOInterfaceNamePrefix", "en");
    if (OSNumber *t = OSNumber::withNumber(static_cast<unsigned long long>(IFT_ETHER), 32)) {
        wlan->setProperty("IOInterfaceType", t);
        t->release();
    }
    if (OSNumber *u = OSNumber::withNumber(0ULL, 32)) {
        wlan->setProperty("IOInterfaceUnit", u);
        u->release();
    }
    wlan->setProperty("IOBuiltin", true);
    wlan->setProperty("IOPrimaryInterface", true);
    wlan->setProperty("IO80211InterfaceRole", "Infrastructure");
    if (publishChild(wlan, ctrl, "Opd2515WLAN")) {
        wlan->release();
        gController = ctrl; // kept retained for optional awdl0 child
        gWifi.published = true;
    } else {
        ctrl->release();
    }
}

void publishAwdlRegistry() {
    if (gAwdl.published || !gController) return;
    IO80211Interface *awdl = OSTypeAlloc(IO80211Interface);
    if (!awdl || !awdl->init()) {
        OSSafeReleaseNULL(awdl);
        return;
    }
    awdl->setProperty("IOInterfaceName", "awdl0");
    awdl->setProperty("BSD Name", "awdl0");
    awdl->setProperty("IOInterfaceNamePrefix", "awdl");
    if (OSNumber *t = OSNumber::withNumber(static_cast<unsigned long long>(IFT_ETHER), 32)) {
        awdl->setProperty("IOInterfaceType", t);
        t->release();
    }
    if (OSNumber *u = OSNumber::withNumber(0ULL, 32)) {
        awdl->setProperty("IOInterfaceUnit", u);
        u->release();
    }
    awdl->setProperty("IOBuiltin", true);
    awdl->setProperty("IO80211InterfaceRole", "AWDL");
    if (publishChild(awdl, gController, "Opd2515AWDL")) {
        awdl->release();
        gAwdl.published = true;
    }
}

} // namespace

extern "C" {

void opd2515_wifi_ifnet27_static_init(void) {
    if (__atomic_exchange_n(&gMetaRegistered, 1u, __ATOMIC_ACQ_REL) != 0u) return;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        __atomic_store_n(&gMetaRegistered, 0u, __ATOMIC_RELEASE);
        return;
    }
    opd2515_wifi_ifnet27_ctors();
    (void)OSMetaClass::postModLoad(handle);
}

bool opd2515_ethernet_get_mac(uint8_t out[6]) {
    if (!out) return false;
    ensureWifiMac();
    memcpy(out, gWifi.mac, 6u);
    return true;
}

bool opd2515_ethernet_wifi_attach(int (*output)(void *mbuf),
                                  int (*request)(unsigned long, void *),
                                  int (*kernelRequest)(unsigned long, void *, void *, uint32_t)) {
    if (gWifi.attached) return true;
    ensureWifiMac();
    __atomic_store_n(&gWifi.output, output, __ATOMIC_RELEASE);
    __atomic_store_n(&gWifi.ioctl, request, __ATOMIC_RELEASE);
    __atomic_store_n(&gWifi.kreq, kernelRequest, __ATOMIC_RELEASE);

    struct ifnet_init_eparams p;
    memset(&p, 0, sizeof(p));
    p.ver = IFNET_INIT_CURRENT_VERSION;
    p.len = sizeof(p);
    p.flags = IFNET_INIT_LEGACY | IFNET_INIT_NX_NOAUTO;
    p.name = "en";
    p.unit = 0;
    p.family = IFNET_FAMILY_ETHERNET;
    p.subfamily = IFNET_SUBFAMILY_WIFI;
    p.type = IFT_ETHER;
    p.output = wifiIfOutput;
    p.demux = ether_demux;
    p.add_proto = ether_add_proto;
    p.del_proto = ether_del_proto;
    p.check_multi = ether_check_multi;
    p.framer = ether_frameout;
    p.ioctl = wifiIfIoctl;
    p.event = ifEventStub;
    static const uint8_t kBcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    p.broadcast_addr = kBcast;
    p.broadcast_len = 6u;

    ifnet_t ifp = nullptr;
    errno_t err = ifnet_allocate_extended(&p, &ifp);
    if (err != 0 || !ifp) {
        sm8845_usbcon_printf("[wifi-if27] en0 ifnet_allocate_extended failed: %d\r\n", err);
        return false;
    }
    ifnet_set_mtu(ifp, 1500u);
    ifnet_set_flags(ifp, IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST, 0xffffu);
    ifnet_set_baudrate(ifp, 866000000ULL);
    ifnet_set_hdrlen(ifp, 14u);
    ifnet_set_addrlen(ifp, 6u);
    ifnet_set_eflags(ifp, IFEF_ENQUEUE_MULTI, IFEF_ENQUEUE_MULTI);
    err = ifnet_attach(ifp, nullptr);
    if (err != 0) {
        sm8845_usbcon_printf("[wifi-if27] en0 ifnet_attach failed: %d\r\n", err);
        ifnet_release(ifp);
        return false;
    }
    ifnet_set_lladdr(ifp, gWifi.mac, 6u);
    (void)bpf_attach(ifp, DLT_EN10MB, 14u, nullptr, nullptr);
    ifnet_set_flags(ifp, IFF_UP, IFF_UP);
    gWifi.ifp = ifp;
    gWifi.attached = true;
    sm8845_usbcon_printf("[wifi-if27] en0 attached (%02x:%02x:%02x:%02x:%02x:%02x)\r\n",
                         gWifi.mac[0], gWifi.mac[1], gWifi.mac[2],
                         gWifi.mac[3], gWifi.mac[4], gWifi.mac[5]);
    return true;
}

void opd2515_ethernet_wifi_link(bool up) {
    __atomic_store_n(&gWifi.linkUp, up ? 1u : 0u, __ATOMIC_RELEASE);
    if (!gWifi.ifp) return;
    ifnet_set_flags(gWifi.ifp, up ? (IFF_UP | IFF_RUNNING) : IFF_UP, IFF_UP | IFF_RUNNING);
    postDlLinkEvent("en", 0u, up);
}

void opd2515_ethernet_wifi_speed(uint64_t bps) {
    if (gWifi.ifp && bps) ifnet_set_baudrate(gWifi.ifp, bps);
}

void *opd2515_ethernet_ifnet(void) {
    return gWifi.ifp;
}

void opd2515_ethernet_publish_ready(void) {
    publishWifiRegistry();
    if (gAwdl.attached) publishAwdlRegistry();
}

bool opd2515_ethernet_awdl_attach(int (*output)(void *mbuf),
                                  int (*request)(unsigned long, void *),
                                  int (*kernelRequest)(unsigned long, void *, void *, uint32_t)) {
    if (gAwdl.attached) return true;
    ensureAwdlMac();
    __atomic_store_n(&gAwdl.output, output, __ATOMIC_RELEASE);
    __atomic_store_n(&gAwdl.ioctl, request, __ATOMIC_RELEASE);
    __atomic_store_n(&gAwdl.kreq, kernelRequest, __ATOMIC_RELEASE);

    struct ifnet_init_eparams p;
    memset(&p, 0, sizeof(p));
    p.ver = IFNET_INIT_CURRENT_VERSION;
    p.len = sizeof(p);
    p.flags = IFNET_INIT_LEGACY | IFNET_INIT_NX_NOAUTO;
    p.name = "awdl";
    p.unit = 0;
    p.family = IFNET_FAMILY_ETHERNET;
    p.subfamily = IFNET_SUBFAMILY_WIFI;
    p.type = IFT_ETHER;
    p.output = awdlIfOutput;
    p.demux = ether_demux;
    p.add_proto = ether_add_proto;
    p.del_proto = ether_del_proto;
    p.check_multi = ether_check_multi;
    p.framer = ether_frameout;
    p.ioctl = awdlIfIoctl;
    p.event = ifEventStub;
    static const uint8_t kBcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    p.broadcast_addr = kBcast;
    p.broadcast_len = 6u;

    ifnet_t ifp = nullptr;
    errno_t err = ifnet_allocate_extended(&p, &ifp);
    if (err != 0 || !ifp) {
        sm8845_usbcon_printf("[wifi-if27] awdl0 ifnet_allocate_extended failed: %d\r\n", err);
        return false;
    }
    ifnet_set_mtu(ifp, 1500u);
    ifnet_set_flags(ifp, IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST, 0xffffu);
    ifnet_set_baudrate(ifp, 433000000ULL);
    ifnet_set_hdrlen(ifp, 14u);
    ifnet_set_addrlen(ifp, 6u);
    ifnet_set_eflags(ifp, IFEF_ENQUEUE_MULTI | IFEF_AWDL, IFEF_ENQUEUE_MULTI | IFEF_AWDL);
    err = ifnet_attach(ifp, nullptr);
    if (err != 0) {
        sm8845_usbcon_printf("[wifi-if27] awdl0 ifnet_attach failed: %d\r\n", err);
        ifnet_release(ifp);
        return false;
    }
    ifnet_set_lladdr(ifp, gAwdl.mac, 6u);
    (void)bpf_attach(ifp, DLT_EN10MB, 14u, nullptr, nullptr);
    ifnet_set_flags(ifp, IFF_UP, IFF_UP);
    gAwdl.ifp = ifp;
    gAwdl.attached = true;
    publishAwdlRegistry();
    sm8845_usbcon_printf("[wifi-if27] awdl0 attached (%02x:%02x:%02x:%02x:%02x:%02x)\r\n",
                         gAwdl.mac[0], gAwdl.mac[1], gAwdl.mac[2],
                         gAwdl.mac[3], gAwdl.mac[4], gAwdl.mac[5]);
    return true;
}

void opd2515_ethernet_awdl_link(bool up) {
    __atomic_store_n(&gAwdl.linkUp, up ? 1u : 0u, __ATOMIC_RELEASE);
    if (!gAwdl.ifp) return;
    ifnet_set_flags(gAwdl.ifp, up ? (IFF_UP | IFF_RUNNING) : IFF_UP, IFF_UP | IFF_RUNNING);
    postDlLinkEvent("awdl", 0u, up);
}

void *opd2515_ethernet_awdl_ifnet(void) {
    return gAwdl.ifp;
}

bool opd2515_ethernet_awdl_mac(uint8_t out[6]) {
    if (!out) return false;
    ensureAwdlMac();
    memcpy(out, gAwdl.mac, 6u);
    return true;
}

void opd2515_ethernet_awdl_set_mac(const uint8_t mac[6]) {
    if (!mac) return;
    memcpy(gAwdl.mac, mac, 6u);
    gAwdl.macValid = true;
    if (gAwdl.ifp) {
        ifnet_set_lladdr(gAwdl.ifp, gAwdl.mac, 6u);
    }
}

void opd2515_ethernet_awdl_post_event(uint32_t code, const void *payload, size_t len) {
    char ifName[16] = "awdl0";
    struct kev_msg msg;
    memset(&msg, 0, sizeof(msg));
    msg.vendor_code = KEV_VENDOR_APPLE;
    msg.kev_class = 6u;    // KEV_IEEE80211_CLASS
    msg.kev_subclass = 1u; // KEV_APPLE80211_SUBCLASS
    msg.event_code = code;
    msg.dv[0].data_length = sizeof(ifName);
    msg.dv[0].data_ptr = ifName;
    if (payload && len > 0u) {
        msg.dv[1].data_length = static_cast<uint32_t>(len);
        msg.dv[1].data_ptr = const_cast<void *>(payload);
    }
    (void)opd2515_wifi_kev_post(&msg);
}

} // extern "C"
