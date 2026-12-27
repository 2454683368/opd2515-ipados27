#!/usr/bin/env python3
"""Build the OPD2515 iPadOS 27 (24A446) display, GPU, HID and key-store archive."""
import runpy
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from kernel_target import ARCH, IOS_VERSION, TRIPLE, check_object

BUILD = os.environ.get('UNIXNU_IPSW_BUILD') or '24A446'
MACOS = os.environ.get('UNIXNU_XNU_TARGET') == 'macosx'
if ARCH != 'arm64e' or IOS_VERSION.split('.')[0] != '27' or BUILD != '24A446' or MACOS:
    raise SystemExit('build-opd2515-legacy-display-27.py supports arm64e iPadOS 27 (24A446).')

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/native-legacy-display'
OUT.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(ROOT / 'kits/XnuPrelink'))
ABI_PATH = Path(__file__).resolve().with_name(f'legacy-display-{BUILD}.json')
abi = json.loads(ABI_PATH.read_text())
BASE = abi.get('base_slots', 168)
slide = int(abi['collection_slide'], 16)
slots = [(int(t, 16), int(d, 16)) for t, d in abi['slots']]
D, R = abi['display'], abi['request']


def run(cmd, **kw):
    return subprocess.check_output([str(x) for x in cmd], timeout=300, **kw)


def require(v, why):
    if not v:
        raise SystemExit(why)


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def discriminator(name):
    """clang ptrauth_string_discriminator: SipHash-2-4 with fixed key, modulo 0xffff, plus one."""
    mask = (1 << 64) - 1
    rotl = lambda x, b: ((x << b) | (x >> (64 - b))) & mask  # noqa: E731
    key = bytes([0xb5, 0xd4, 0xc9, 0xeb, 0x79, 0x10, 0x4a, 0x79, 0x6f, 0xec, 0x8b, 0x1b, 0x42, 0x87, 0x81, 0xd4])
    k0, k1 = struct.unpack('<2Q', key)
    v = [0x736f6d6570736575 ^ k0, 0x646f72616e646f6d ^ k1, 0x6c7967656e657261 ^ k0, 0x7465646279746573 ^ k1]

    def rounds(n):
        for _ in range(n):
            v[0] = (v[0] + v[1]) & mask; v[1] = rotl(v[1], 13) ^ v[0]; v[0] = rotl(v[0], 32)
            v[2] = (v[2] + v[3]) & mask; v[3] = rotl(v[3], 16) ^ v[2]
            v[0] = (v[0] + v[3]) & mask; v[3] = rotl(v[3], 21) ^ v[0]
            v[2] = (v[2] + v[1]) & mask; v[1] = rotl(v[1], 17) ^ v[2]; v[2] = rotl(v[2], 32)
    data = name.encode()
    full = len(data) & ~7
    for i in range(0, full, 8):
        m = struct.unpack_from('<Q', data, i)[0]
        v[3] ^= m; rounds(2); v[0] ^= m
    b = len(data) << 56 & mask
    for i, c in enumerate(data[full:]):
        b |= c << (8 * i)
    v[3] ^= b; rounds(2); v[0] ^= b; v[2] ^= 0xff; rounds(4)
    return (v[0] ^ v[1] ^ v[2] ^ v[3]) % 0xffff + 1


PROTOTYPES = {
    'isMainDisplay': 'bool isMainDisplay()', 'getDotPitch': 'IOReturn getDotPitch(uint32_t *)',
    'supportedFrameInfo': 'IOReturn supportedFrameInfo(uint32_t,uint32_t *,char *,uint32_t *)=0',
    'getDisplayDimensions': 'void getDisplayDimensions(uint32_t *,uint32_t *)', 'startHardware': 'bool startHardware()',
    'kickSwapQueue': 'void kickSwapQueue()', 'completeCurrentSwap': 'void completeCurrentSwap()',
    'validateSwap': 'bool validateSwap(const OriginalLegacySwapRequest *)',
    'getRefreshAttributes': 'bool getRefreshAttributes(uint64_t *,bool)',
    'collectCompletionReports': 'IOReturn collectCompletionReports(uint32_t,void *,uint32_t *,uint32_t)=0',
    'applyStateRequest': 'int applyStateRequest(OriginalLegacyStateRequest *,bool)',
    'cancelSwapsAfterTimeout': 'bool cancelSwapsAfterTimeout()',
    'create_default_fb_surface': 'void create_default_fb_surface()',
}
PROTOTYPES = abi.get('prototypes', PROTOTYPES)
by_slot = {slot: name for name, slot in abi['methods'].items()}
PURE_TARGET = int(abi['pure_target'], 16) if 'pure_target' in abi else slots[214][0]
pure = {i for i, (t, _) in enumerate(slots) if t == PURE_TARGET}
renames = []
for base, (name, suffix) in abi['names'].items():
    mangled = f'_ZN25IOMobileFramebufferLegacy{len(name)}{name}{suffix}'
    slot = abi['methods'].get(base) or int(base[len('opaque'):])
    require(discriminator(mangled) == slots[slot][1], f'Reviewed name {name} has the diversity of slot {slot}')
    renames.append(f'#define {base} {name}\n')
leaves = ' '.join(f'LEAF({i})' for i in abi['leaves'])

header = f'''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Generated from {ABI_PATH.name} for arm64e iPadOS 27 (24A446).
#pragma once
#include <IOKit/IOService.h>
#include <libkern/libkern.h>
extern "C" OSObject *native_legacy_default_surface_create(OSObject *,uint32_t,uint32_t);
struct OriginalLegacySwapRequest;
struct OriginalLegacyStateRequest {{uint32_t skipRequested,requested,skipPowered,powered;uint8_t changed;uint8_t pad[11];}};
static constexpr unsigned kLegacyVsyncClients={D['vsync_clients']};
static constexpr unsigned kRequestRect0={R['rect0']},kRequestRect1={R['rect1']},kRequestMasks={R['masks']},kRequestOptions={R['options']},kRequestDims={R['dims']},kRequestSurfaces={R['surfaces']},kRequestNext={R['next']};
#define NATIVE_LEGACY_LEAVES(LEAF) {leaves}
#define NATIVE_LEGACY_DEFAULT_SURFACE 1
#define NATIVE_LEGACY_CANCEL_SWAPS 1
static constexpr unsigned kLegacyDefaultSurface={D['default_surface']};
{''.join(renames)}class IOMobileFramebufferLegacy : public IOService {{
 OSDeclareAbstractStructors(IOMobileFramebufferLegacy)
 unsigned char originalPrivate[{abi['instance_size']}-sizeof(IOService)];
public:
 bool installDefaultSurface(uint32_t width,uint32_t height) {{
  auto self=reinterpret_cast<unsigned char *>(this);
  OSObject *root=nullptr,*surface=nullptr;
  memcpy(&surface,self+kLegacyDefaultSurface,sizeof(surface));
  if(surface)return true;
  memcpy(&root,self+{D['surface_root']},sizeof(root));
  if(!root)return false;
  surface=native_legacy_default_surface_create(root,width,height);
  if(!surface)return false;
  memcpy(self+kLegacyDefaultSurface,&surface,sizeof(surface));
  return true;
 }}
 void installBootDimensions(uint32_t width,uint32_t height) {{
  memcpy(reinterpret_cast<unsigned char *>(this)+{D['width']},&width,4);memcpy(reinterpret_cast<unsigned char *>(this)+{D['height']},&height,4);
 }}
 const OriginalLegacySwapRequest *pendingSwapRequest() const {{
  const OriginalLegacySwapRequest *request=nullptr;
  memcpy(&request,reinterpret_cast<const unsigned char *>(this)+{D['head']},sizeof(request));return request;
 }}
 const OriginalLegacySwapRequest *queuedAfter(const OriginalLegacySwapRequest *request) const {{
  if(!request)return nullptr;
  const OriginalLegacySwapRequest *next=nullptr;
  memcpy(&next,reinterpret_cast<const unsigned char *>(request)+kRequestNext,sizeof(next));return next;
 }}
 bool activateOnlyPendingSwap(const OriginalLegacySwapRequest *request) {{
  auto self=reinterpret_cast<unsigned char *>(this);
  auto bytes=reinterpret_cast<const unsigned char *>(request);
  const void *current=nullptr,*head=nullptr,*tail=nullptr,*next=nullptr,*previous=nullptr;
  memcpy(&current,self+{D['current']},8);memcpy(&head,self+{D['head']},8);memcpy(&tail,self+{D['tail']},8);
  if(!request || current || head!=request)return false;
  memcpy(&next,bytes+{R['next']},8);memcpy(&previous,bytes+{R['prev']},8);
  if(previous!=self+{D['head']})return false;
  if(next) {{
   const void *link=self+{D['head']};
   memcpy(const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(next))+{R['prev']},&link,8);
  }} else if(tail!=bytes+{R['next']})return false;
  memcpy(self+{D['current']},&request,8);
  if(next) {{memcpy(self+{D['head']},&next,8);}}
  else {{const void *empty=nullptr,*emptyTail=self+{D['head']};memcpy(self+{D['head']},&empty,8);memcpy(self+{D['tail']},&emptyTail,8);}}
  return true;
 }}
 void free() override;
 bool init(OSDictionary *properties=nullptr) override;
 IOReturn setProperties(OSObject *) override;
 void systemWillShutdown(IOOptionBits) override;
 IOService *probe(IOService *,SInt32 *) override;
 bool start(IOService *) override;
 void stop(IOService *) override;
 IOWorkLoop *getWorkLoop() const override;
 IOReturn newUserClient(task_t,void *,UInt32,IOUserClient **) override;
 IOReturn setPowerState(unsigned long,IOService *) override;
'''
for i in range(BASE, len(slots)):
    if i in by_slot:
        header += f' virtual {PROTOTYPES[by_slot[i]]};\n'
    elif i in pure:
        header += f' virtual __attribute__((noreturn)) void opaque{i}()=0;\n'
    else:
        header += f' virtual __attribute__((deprecated("Unclassified ABI: never call from source"))) void opaque{i}();\n'
header += f'}};\nstatic_assert(sizeof(IOMobileFramebufferLegacy)=={abi["instance_size"]},"Actual original instance extent");\n'
(OUT / 'OriginalLegacyFramebufferABI.h').write_text(header)

r = json.loads((ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json').read_text().strip().rstrip(','))
r_c = json.loads((ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT/startup.o.json').read_text().strip().rstrip(','))


def compile_cpp(src, dst, extra=(), prepend=()):
    cmd, args, i = [], r['arguments'], 0
    while i < len(args):
        value = args[i]
        if i == 0:
            cmd.append(value)
            cmd.extend(prepend)
        elif value == r['file']:
            cmd.append(str(src))
        elif value == '-o':
            cmd += ['-o', str(dst)]
            i += 1
        elif value in ('-MF', '-MT', '-MQ', '-MJ'):
            i += 1
        elif value in ('-MD', '-MMD', '-MP'):
            pass
        elif value == '-Xclang' and args[i + 1].startswith('-W'):
            i += 1
        elif not value.startswith('-W'):
            cmd.append(value)
        i += 1
    cmd += ['-Wall', '-Wextra', '-Werror', '-Wno-unknown-warning-option', '-Wno-unused-parameter', '-Wno-unnecessary-virtual-specifier', '-Wno-c99-designator',
            '-Wno-reorder-init-list', '-Wno-deprecated-enum-enum-conversion', '-Wno-deprecated-anon-enum-enum-conversion', '-I', str(ROOT / '.cache/xnu-work/osfmk'),
            '-mgeneral-regs-only', '-I', str(KITS), '-I', str(KITS / 'qcom'), '-I', str(OUT), *extra]
    run(cmd, cwd=r['directory'])


def compile_c(src, dst, extra=()):
    cmd, args, i = [], r_c['arguments'], 0
    while i < len(args):
        value = args[i]
        if value == r_c['file']:
            cmd.append(str(src))
        elif value == '-o':
            cmd += ['-o', str(dst)]
            i += 1
        elif value in ('-MF', '-MT', '-MQ', '-MJ'):
            i += 1
        elif value in ('-MD', '-MMD', '-MP'):
            pass
        elif value == '-Xclang' and args[i + 1].startswith('-W'):
            i += 1
        elif not value.startswith('-W'):
            cmd.append(value)
        i += 1
    cmd += ['-Wall', '-Wextra', '-Werror', '-Wno-unknown-warning-option', '-Wno-unused-parameter',
            '-I', str(ROOT / '.cache/xnu-work/osfmk'),
            '-mgeneral-regs-only', '-I', str(KITS), '-I', str(KITS / 'qcom'), '-I', str(OUT), *extra]
    run(cmd, cwd=r_c['directory'])


KITS = ROOT / 'kits/opd2515'


def stage_display(original):
    """Adapt the pinned GopFramebuffer in OUT. Never map SM8550 MDP registers on SM8845P."""
    text = original

    def replace(old, new, until=None):
        nonlocal text
        require(text.count(old) == 1, f'GopFramebuffer anchor changed: {old[:80]}')
        if until:
            start = text.index(old)
            old = text[start:text.index(until, start)]
        text = text.replace(old, new, 1)

    replace('extern "C" __attribute__((weak)) unsigned native_legacy_refresh_hz', '''extern "C" {
unsigned native_legacy_refresh_hz(void);
bool opd2515_scanout_start(void);
bool opd2515_dpu_flip(uint32_t, uint32_t);
bool opd2515_dpu_flushed(void);
void opd2515_dpu_direct_undo(void);
int opd2515_dpu_vblank_register(void (*)(void *), void *);
void opd2515_dpu_vblank_arm(bool);
bool opd2515_dpu_vblank_teardown(void);
bool opd2515_gpu_agx_up(void);
}
''', '// The unchanged original setDisplayRefreshProperties')
    replace('    // Direct scanout state, used on the work loop only.', '', '    struct DirectSlot')
    replace('    IOMemoryMap *mdpMap=', '', '    uint64_t *directPages')
    replace('        if(!directBoot && mdp &&', '', '        if(entry==shownSlot)')
    replace('    static constexpr uint32_t kVig[2]', '''    static constexpr uint32_t kBootIova=0xfc800000U,kBootStride=6720;
    IOInterruptEventSource *panelIrq=nullptr;
    uint64_t lastTick=0;
    static void panelWake(void *ctx) {
        static_cast<IOInterruptEventSource *>(ctx)->interruptOccurred(nullptr,nullptr,0);
    }
    static void panelFired(OSObject *owner,IOInterruptEventSource *,int) {
        auto *d=static_cast<NativeLegacyDisplay *>(owner);
        if(!d->vsyncArmed || !d->vsyncTimer || !d->panelIrq)return;
        if(mach_absolute_time()-d->lastTick<d->vsyncInterval/2)return;
        d->vsyncTimer->cancelTimeout();
        d->vsyncTick();
    }
    void startPanelIrq(IOWorkLoop *loop) {
        unsigned enabled=0;
        if(!vsyncTimer || !PE_parse_boot_argn("dpu-hw-vblank",&enabled,sizeof(enabled)) || !enabled)return;
        auto *irq=IOInterruptEventSource::interruptEventSource(this,&NativeLegacyDisplay::panelFired);
        if(!irq)return;
        if(loop->addEventSource(irq)!=kIOReturnSuccess){irq->release();return;}
        if(opd2515_dpu_vblank_register(&NativeLegacyDisplay::panelWake,irq)!=0){
            loop->removeEventSource(irq);irq->release();return;
        }
        panelIrq=irq;
        irq->enable();
        if(vsyncArmed)opd2515_dpu_vblank_arm(true);
    }
    void stopPanelIrq() {
        if(!panelIrq)return;
        opd2515_dpu_vblank_arm(false);
        const bool drained=opd2515_dpu_vblank_teardown();
        panelIrq->disable();
        if(auto *loop=getWorkLoop())loop->removeEventSource(panelIrq);
        // An overdue ISR still owns the callback context. Never free it underneath that ISR.
        if(drained)panelIrq->release();
        panelIrq=nullptr;
    }
''', '    static void fenceWakeCallback')
    replace('        if(mode<2 || !&native_ufs_dpu_map', '''        if(mode<2 || !primary || !bootMapping || bootMapping->getPhysicalAddress()!=kBootIova ||
           !&native_ufs_dpu_map || !&native_ufs_dpu_state)return;
''', '        directPages=static_cast')
    replace('        if(!mdpMap || !directPages', '''        const bool fenceAdded=fenceTimer && loop->addEventSource(fenceTimer)==kIOReturnSuccess;
        const bool latchAdded=latchTimer && loop->addEventSource(latchTimer)==kIOReturnSuccess;
        if(!directPages || !fenceAdded || !latchAdded || !opd2515_scanout_start()) {
            if(latchAdded)loop->removeEventSource(latchTimer);
            if(fenceAdded)loop->removeEventSource(fenceTimer);
            OSSafeReleaseNULL(latchTimer);OSSafeReleaseNULL(fenceTimer);
''', '            if(directPages){IOFreeData')
    replace('        mdp=reinterpret_cast<volatile uint32_t *>(mdpMap->getVirtualAddress());',
            '        startPanelIrq(loop);')
    replace('        for(uint32_t vig:kVig)', '''        if(!opd2515_dpu_flip(iova,stride)){directOn=false;stopPanelIrq();}
    }
''', '    // The slot that holds this surface')
    replace('        // Preserve the CPU-only backend when no GPU fence interface is linked.\n'
            '        if(!&native_adreno_surface_fence && !&native_adreno_fences_detail && !&native_adreno_fences) {\n'
            '            *outE1={};\n'
            '            gpuTraceEvent(GpuTraceDisplayFence,0,traceId(request),0,0,0,0,0,0,0,4);return true;\n'
            '        }',
            '        // Preserve the CPU-only backend when no GPU fence interface is linked or before A829 is up.\n'
            '        if((!&native_adreno_surface_fence && !&native_adreno_fences_detail && !&native_adreno_fences) || !opd2515_gpu_agx_up()) {\n'
            '            disarmFenceWatch();\n'
            '            if(fenceTimer)fenceTimer->cancelTimeout();\n'
            '            *outE1={};\n'
            '            fenceFor=nullptr;\n'
            '            gpuTraceEvent(GpuTraceDisplayFence,0,traceId(request),0,0,0,0,0,0,0,4);return true;\n'
            '        }')
    replace('const uint32_t flush=mdp[kCtlFlush/4];', 'const uint32_t flush=opd2515_dpu_flushed()?0u:3u;')
    replace('        ++directClock;', '''        const uint64_t pitch=native_legacy_surface_stride(surface);
        if(pitch<kBootStride || pitch>16384 || memory->getLength()<pitch*2520)return -1;
        ++directClock;''')
    replace('if(!pa || (pa&0xfff) || !length)', 'if(!pa || (pa&0xfff) || !length || (length&0xfff))')
    replace('        vsyncArmed=true;vsyncNext=', '''        if(panelIrq)opd2515_dpu_vblank_arm(true);
        vsyncArmed=true;vsyncNext=''')
    replace('if(!vsyncWanted()){native_legacy_vsync_observed', 'if(!vsyncWanted()){if(panelIrq)opd2515_dpu_vblank_arm(false);native_legacy_vsync_observed')
    # A missing hardware edge must not stall CA. Use the existing timer as a watchdog.
    replace('        native_legacy_vsync_notify(this,now,', '''        lastTick=now;
        if(panelIrq)vsyncNext=now;
        native_legacy_vsync_notify(this,now,''')
    replace('vsyncArmed=true;vsyncTimer->wakeAtTime(vsyncNext);',
            'vsyncArmed=true;vsyncTimer->wakeAtTime(vsyncNext+(panelIrq?vsyncInterval/2:0));')
    replace('    void stopVsync() {', '    void stopVsync() {\n        stopPanelIrq();')
    replace('            d->directOn=false;', '''            if(d->directOn)opd2515_dpu_direct_undo();
            d->directOn=false;''')
    replace('        if(logicalPM){PMstop();logicalPM=false;}\n        primary=false;', '''        if(directPages){
            for(auto &slot:directSlots)if(slot.memory){
                slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);
            }
            IOFreeData(directPages,8192*sizeof(uint64_t));directPages=nullptr;
        }
        if(logicalPM){PMstop();logicalPM=false;}
        primary=false;''')
    require('mdp[' not in text and 'mdpMap' not in text and '0xae01000' not in text, 'SM8550 display access remains')
    return text


gop_sources = ROOT / 'drivers/GopFramebuffer'
display_src = OUT / 'NativeLegacyDisplay.cpp'
display_src.write_text(stage_display((gop_sources / display_src.name).read_text()))
compile_cpp(display_src, OUT / 'NativeLegacyDisplay.o', extra=('-I', str(gop_sources)))
check_object((OUT / 'NativeLegacyDisplay.o').read_bytes(), 'NativeLegacyDisplay')


def macho(data):
    magic, cpu, _, _, count = struct.unpack_from('<5I', data)
    require(magic == 0xfeedfacf and cpu == 0x100000c, 'arm64 Mach-O object')
    commands, segments, offset = [], [], 32
    for _ in range(count):
        command, size = struct.unpack_from('<2I', data, offset)
        commands.append((command, offset, size))
        if command == 0x19:
            nsects = struct.unpack_from('<I', data, offset + 64)[0]
            sections = []
            for i in range(nsects):
                at = offset + 72 + 80 * i
                va, length, fileoff = struct.unpack_from('<QQI', data, at + 32)
                sections.append({'name': data[at:at + 16].rstrip(b'\0').decode(), 'va': va, 'size': length,
                                 'fileoff': fileoff, 'command_offset': at})
            segments.append({'sections': sections})
        offset += size
    return {'commands': commands, 'segments': segments}


obj = OUT / 'NativeLegacyDisplay.o'
raw = obj.read_bytes()
image = macho(raw)
st = next(p for c, p, _ in image['commands'] if c == 2)
sy, count, strings, _ = struct.unpack_from('<4I', raw, st + 8)
symbols = []
for i in range(count):
    ix, kind, section, _, va = struct.unpack_from('<IBBHQ', raw, sy + i * 16)
    symbols.append((raw[strings + ix:raw.index(b'\0', strings + ix)].decode(), va, kind))
vtable = next(va for name, va, _ in symbols if name == '__ZTV19NativeLegacyDisplay')
entries = {}
for segment in image['segments']:
    for sec in segment['sections']:
        if sec['va'] <= vtable < sec['va'] + sec['size']:
            ro, rc = struct.unpack_from('<2I', raw, sec['command_offset'] + 56)
            for i in range(rc):
                offset, bits = struct.unpack_from('<2I', raw, ro + i * 8)
                if bits >> 27 & 1 and bits >> 25 & 3 == 3 and bits >> 28 == 11:
                    word = struct.unpack_from('<Q', raw, sec['fileoff'] + offset)[0]
                    entries[sec['va'] + offset] = (symbols[bits & 0xffffff][0], word)
compiled = [entries.get(vtable + 16 + i * 8) for i in range(len(slots))]
require(all(compiled) and vtable + 16 + len(slots) * 8 not in entries, f'Exact owned {len(slots)}-entry vtable')
for i, (name, word) in enumerate(compiled):
    require(word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == slots[i][1],
            f'Slot {i} ({name}) signed with IA, address diversity and original diversity {slots[i][1]:#x}')
family = range(*(int(x, 16) for x in abi['family_text'])) if 'family_text' in abi else range(0xfffffe000a27c000, 0xfffffe000a29a000)
bindings = {name: int(va, 16) + slide for name, va in abi['bindings'].items()}
owned, native = [], []
for i, (name, _) in enumerate(compiled):
    if name.startswith(('__ZN19NativeLegacyDisplay', '__ZNK19NativeLegacyDisplay')):
        owned.append(i)
    elif '25IOMobileFramebufferLegacy' in name:
        require(i not in pure, f'No unresolved original abstract target at slot {i}')
        require(bindings.get(name, slots[i][0] + slide) == slots[i][0] + slide, 'One original address per name')
        bindings[name] = slots[i][0] + slide
    else:
        require(i < BASE and slots[i][0] not in family, f'Slot {i} ({name}) is inherited unchanged by original family')
        native.append(i)
require(pure <= set(owned), 'Every original abstract slot is implemented by the owned backend')
undefined = {n for n, _, k in symbols if k == 1 and 'IOMobileFramebufferLegacy' in n}
require(undefined <= set(bindings), 'Every original-class import is bound: ' + ', '.join(sorted(undefined - set(bindings))))

DATA = {'__ZN25IOMobileFramebufferLegacy10gMetaClassE', '__ZTV25IOMobileFramebufferLegacy'}
text, addresses = '.text\n.p2align 2\n', ''
for name, va in sorted(bindings.items()):
    target = f'{va:#x}'
    if name in DATA:
        addresses += f'.globl {name}\n.set {name}, {va:#x}\n'
    else:
        addresses += f'.globl {name}.original\n.set {name}.original, {target}\n'
        text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
(OUT / 'original-bindings.S').write_text(text)
(OUT / 'original-addresses.S').write_text(addresses)
sdk = run(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'], text=True).strip()
run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c', OUT / 'original-bindings.S', '-o', OUT / 'original-bindings.o'])
run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c', OUT / 'original-addresses.S', '-o', OUT / 'original-addresses.o'])
llvm = Path(run(['brew', '--prefix', 'llvm'], text=True).strip()) / 'bin'
late = OUT / 'NativeLegacyDisplay.late.o'
run([llvm / 'llvm-objcopy', '--remove-section=__DATA,__mod_init_func', '--globalize-symbol=__GLOBAL__sub_I_NativeLegacyDisplay.cpp', obj, late])

source = KITS / 'LegacyDisplayProbe.cpp'
compile_cpp(source, OUT / 'LegacyDisplayProbe.o')

support = OUT / 'LegacyDisplaySupport27.cpp'
support.write_text('''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Generated by build-opd2515-legacy-display-27.py.
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);
extern "C" OSObject *native_legacy_surface_create(OSObject *,void *,OSDictionary *);
extern "C" IOReturn native_legacy_surface_allocate(OSObject *);
extern "C" uint64_t native_legacy_surface_width(OSObject *),native_legacy_surface_height(OSObject *);
extern "C" uint64_t native_legacy_surface_stride(OSObject *);
extern "C" uint32_t native_legacy_surface_format(OSObject *),native_legacy_surface_planes(OSObject *);
extern "C" OSObject *native_legacy_default_surface_create(OSObject *root,uint32_t width,uint32_t height) {
    if(!root || !width || !height || width>16384 || height>16384)return nullptr;
    const uint64_t stride=(uint64_t(width)*4+127)&~uint64_t(127);
    const uint64_t bytes=(stride*height+4095)&~uint64_t(4095);
    OSDictionary *properties=OSDictionary::withCapacity(6);
    if(!properties)return nullptr;
    const char *keys[]={"IOSurfaceWidth","IOSurfaceHeight","IOSurfaceBytesPerRow",
                        "IOSurfaceBytesPerElement","IOSurfacePixelFormat","IOSurfaceAllocSize"};
    const uint64_t values[]={width,height,stride,4,0x42475241,bytes};
    bool valid=true;
    for(unsigned i=0;i<6 && valid;++i) {
        OSNumber *number=OSNumber::withNumber(values[i],64);
        valid=number && properties->setObject(keys[i],number);
        if(number)number->release();
    }
    OSObject *surface=valid?native_legacy_surface_create(root,nullptr,properties):nullptr;
    properties->release();
    if(!surface){printf("opd2515-fb: default surface factory failed\\n");return nullptr;}
    IOReturn status=native_legacy_surface_allocate(surface);
    IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
    valid=status==kIOReturnSuccess && memory && memory->getLength()>=bytes &&
          native_legacy_surface_width(surface)==width && native_legacy_surface_height(surface)==height &&
          native_legacy_surface_stride(surface)==stride && native_legacy_surface_format(surface)==0x42475241 &&
          native_legacy_surface_planes(surface)==0;
    printf("opd2515-fb: default surface %p status 0x%x valid %u %ux%u stride %llu bytes %llu\\n",
           surface,status,valid,width,height,stride,bytes);
    if(!valid){surface->release();return nullptr;}
    return surface;
}
extern "C" uint64_t native_legacy_surface_allocation(OSObject *surface) {
    IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);return memory?memory->getLength():0;
}
extern "C" {char boot_progress_ext[8][48];}
extern "C" int boot_progress_prepare_scanout(void) {return 1;}
extern "C" void boot_progress_cancel_scanout(void) {}
extern "C" void boot_progress_stage(const char *) {}
extern "C" int boot_progress_pulse_anchor(uintptr_t,uint64_t,unsigned,unsigned,unsigned) {return 0;}

''' + f'''extern "C" const unsigned native_legacy_request_layout[6] = {{
    {R['rect0']}, {R['rect1']}, {R['masks']}, {R['options']}, {R['dims']}, {R['surfaces']}
}};
''')
compile_cpp(support, OUT / 'LegacyDisplaySupport27.o')

keystore_source = KITS / 'KeyStoreProbe.cpp'
compile_cpp(keystore_source, OUT / 'KeyStoreProbe.o')
print(run(['python3', ROOT / 'scripts/build-arm-driver.py', 'NativeKeyStoreEvents'], text=True), end='')
keyevents = ROOT / 'build/apple-key-store-state'
keyevents_late = keyevents / 'NativeKeyStoreEvents.late.o'
run([llvm / 'llvm-objcopy', '--remove-section=__DATA,__mod_init_func', '--globalize-symbol=__GLOBAL__sub_I_NativeKeyStoreEvents.cpp',
     keyevents / 'NativeKeyStoreEvents.o', keyevents_late])

print(run(['python3', ROOT / 'scripts/build-arm-driver.py', 'NativeGOPPresenter'], text=True), end='')
gop = ROOT / 'build/native-gop-presenter'
gop_late = gop / 'NativeGOPPresenter.late.o'
run([llvm / 'llvm-objcopy', '--remove-section=__DATA,__mod_init_func', '--globalize-symbol=__GLOBAL__sub_I_NativeGOPPresenter.cpp',
     gop / 'NativeGOPPresenter.o', gop_late])

# Wave 2: iPadOS 27 NativeHidInput (10-finger touch + 1680x2520 edge gestures + consumer buttons)
#         + Goodix GT9966 SPI HBP (Opd2515TouchProbe + QcomGeniSpi) + SPMI buttons bridge.
input_objects = []
hid_src = KITS / 'NativeHidInput.cpp'
hid_abi_path = Path(__file__).resolve().with_name(f'hid-device-{BUILD}.json')
require(hid_src.is_file() and hid_abi_path.is_file(), 'Wave 3 requires the HID bridge and 24A446 HID ABI')
hid_ref = ROOT / 'refer/IOHIDFamily'
hid_inc = OUT / 'hid-headers/include'
for src_dir, rel in ((hid_ref / 'IOHIDFamily', 'IOKit/hid'),
                     (hid_ref / 'IOHIDSystem/IOKit/hidsystem', 'IOKit/hidsystem')):
    dst_dir = hid_inc / rel
    dst_dir.mkdir(parents=True, exist_ok=True)
    for p in sorted(src_dir.glob('*.h')):
        shutil.copyfile(p, dst_dir / p.name)
macos_sdk = Path(run(['xcrun', '--sdk', 'macosx', '--show-sdk-path'], text=True).strip())
shutil.copyfile(macos_sdk / 'usr/include/TargetConditionals.h', hid_inc / 'TargetConditionals.h')
sdk_kernel = macos_sdk / 'System/Library/Frameworks/Kernel.framework/Versions/A/Headers'
sdk_path = Path(run(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'], text=True).strip())
hid_obj = OUT / 'NativeHidInput.o'
compile_cpp(hid_src, hid_obj,
            extra=('-DNATIVE_HID_SOURCE_API=1', '-mgeneral-regs-only'),
            prepend=('-I', str(hid_inc), '-idirafter', str(sdk_kernel)))

hid_abi = json.loads(hid_abi_path.read_text())
hid_slots = [(int(t, 16), int(d, 16)) for t, d in hid_abi['slots']]
hid_pure = {i for i, (t, _) in enumerate(hid_slots) if t == PURE_TARGET}

def object_symbols(data):
    commands = macho(data)['commands']
    st = next(p for c, p, _ in commands if c == 2)
    sy, count, strings, _ = struct.unpack_from('<4I', data, st + 8)
    found = []
    for i in range(count):
        ix, kind, _, _, va = struct.unpack_from('<IBBHQ', data, sy + i * 16)
        found.append((data[strings + ix:data.index(b'\0', strings + ix)].decode(), va, kind))
    return found

def object_vtable(data, found, name, count):
    va = next(v for n, v, _ in found if n == name)
    entries = {}
    for segment in macho(data)['segments']:
        for sec in segment['sections']:
            if sec['va'] <= va < sec['va'] + sec['size']:
                ro, rc = struct.unpack_from('<2I', data, sec['command_offset'] + 56)
                for i in range(rc):
                    offset, bits = struct.unpack_from('<2I', data, ro + i * 8)
                    if bits >> 27 & 1 and bits >> 25 & 3 == 3 and bits >> 28 == 11:
                        entries[sec['va'] + offset] = (
                            found[bits & 0xffffff][0],
                            struct.unpack_from('<Q', data, sec['fileoff'] + offset)[0],
                        )
    return [entries.get(va + 16 + i * 8) for i in range(count)]

hid_bindings = {n: int(v, 16) + slide for n, v in hid_abi['bindings'].items()}
by_diversity = {}
for i, (_, d) in enumerate(hid_slots):
    by_diversity.setdefault(d, []).append(i)
slot_of = {}
hid_raw = hid_obj.read_bytes()
hid_found = object_symbols(hid_raw)
vtables = [n for n, _, k in hid_found if n.startswith('__ZTV') and k != 1 and '9MetaClassE' not in n]
for vt_name in vtables:
    for i, entry in enumerate(object_vtable(hid_raw, hid_found, vt_name, len(hid_slots))):
        if entry and '11IOHIDDevice' in entry[0]:
            require(slot_of.setdefault(entry[0], i) == i, f'{entry[0]}: one slot in every owned vtable')
for name in sorted({n for n, _, k in hid_found if k == 1 and ('11IOHIDDevice' in n)} - set(hid_bindings)):
    if name in slot_of:
        slot = slot_of[name]
    else:
        matches = by_diversity.get(discriminator(name[1:]), [])
        require(len(matches) == 1, f'{name}: one original IOHIDDevice slot with its discriminator')
        slot = matches[0]
    require(slot not in hid_pure, f'{name}: not an abstract original slot')
    hid_bindings[name] = hid_slots[slot][0] + slide
for vt_name in vtables:
    entries = object_vtable(hid_raw, hid_found, vt_name, len(hid_slots))
    require(all(entries), f'{vt_name}: at least the {len(hid_slots)} IOHIDDevice entries')
    for i, (name, word) in enumerate(entries):
        require(word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == hid_slots[i][1],
                f'{vt_name} slot {i} ({name}) signed with the original diversity {hid_slots[i][1]:#x}')
        if '11IOHIDDevice' in name:
            require(hid_bindings.get(name) == hid_slots[i][0] + slide, f'{vt_name} slot {i} ({name}) is the original entry')
hid_data = {'__ZN11IOHIDDevice10gMetaClassE', '__ZTV11IOHIDDevice'}
hid_text, hid_addresses = '.text\n.p2align 2\n', ''
for name, va in sorted(hid_bindings.items()):
    if name in hid_data:
        hid_addresses += f'.globl {name}\n.set {name}, {va:#x}\n'
    else:
        hid_addresses += f'.globl {name}.original\n.set {name}.original, {va:#x}\n'
        hid_text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
(OUT / 'hid-bindings.S').write_text(hid_text)
(OUT / 'hid-addresses.S').write_text(hid_addresses)
for stem in ('hid-bindings', 'hid-addresses'):
    run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', str(sdk_path), '-c', OUT / (stem + '.S'), '-o', OUT / (stem + '.o')])
hid_late = OUT / 'NativeHidInput.late.o'
run([llvm / 'llvm-objcopy', '--remove-section=__DATA,__mod_init_func', '--globalize-symbol=__GLOBAL__sub_I_NativeHidInput.cpp',
     hid_obj, hid_late])
compile_cpp(KITS / 'HidInputProbe.cpp', OUT / 'HidInputProbe.o', extra=('-mgeneral-regs-only',))
compile_c(ROOT / 'drivers/QcomGeniSpi/GeniSpi.c', OUT / 'GeniSpi.o',
          extra=('-I', str(ROOT / 'drivers/QcomGeniSpi'), '-mgeneral-regs-only'))
compile_cpp(KITS / 'Opd2515TouchProbe.cpp', OUT / 'Opd2515TouchProbe.o',
            extra=('-I', str(KITS), '-I', str(ROOT / 'drivers/QcomGeniSpi'), '-mgeneral-regs-only'))
compile_cpp(KITS / 'Opd2515InputBridge.cpp', OUT / 'Opd2515InputBridge.o',
            extra=('-I', str(KITS), '-mgeneral-regs-only'))
input_objects = [
    hid_late, OUT / 'hid-bindings.o', OUT / 'hid-addresses.o', OUT / 'HidInputProbe.o',
    OUT / 'GeniSpi.o', OUT / 'Opd2515TouchProbe.o', OUT / 'Opd2515InputBridge.o',
]
print(f'HID (OPD2515 iPadOS 27): {len(hid_bindings)} IOHIDDevice bindings, vtables {vtables} verified + GT9966 SPI + SPMI buttons')

panel_script = KITS / 'panel_mask.py'
runpy.run_path(str(panel_script))['write_header'](OUT / 'Opd2515PanelMask.h')
board_sources = [KITS / name for name in (
    'qcom/FatVolume.c', 'qcom/QcomMdt.c', 'Opd2515Firmware.c', 'Opd2515DpuProbe.cpp',
    'Opd2515Backlight27.cpp', 'Opd2515GpuProbe.cpp', 'Opd2515AgxAccelerator.cpp', 'Opd2515Dog.cpp',
)]
board_objects = []
for src in board_sources:
    output = OUT / (src.stem + '.o')
    compiler = compile_c if src.suffix == '.c' else compile_cpp
    compiler(src, output)
    check_object(output.read_bytes(), src.name)
    if src.stem in ('Opd2515AgxAccelerator', 'Opd2515Backlight27'):
        staged = output.with_suffix('.late.o')
        constructor = '__GLOBAL__sub_I_' + src.name
        run([llvm / 'llvm-objcopy', '--remove-section=__DATA,__mod_init_func',
             '--globalize-symbol=' + constructor, output, staged])
        require(any(n == constructor and k & 1 and k & 14 for n, _, k in object_symbols(staged.read_bytes())),
                f'Missing late initializer for {src.name}')
        output = staged
    board_objects.append(output)

archive = OUT / 'libNativeLegacyDisplay.late.a'
archive.unlink(missing_ok=True)
run(['xcrun', 'ar', 'rcs', archive, late, OUT / 'original-bindings.o', OUT / 'original-addresses.o',
     OUT / 'LegacyDisplayProbe.o', OUT / 'LegacyDisplaySupport27.o', gop_late,
     OUT / 'KeyStoreProbe.o', keyevents_late, *input_objects, *board_objects])

def audit_wave3(storage, display):
    """Check C exports on the two actual archives, after late-constructor rewriting."""
    required = {
        'opd2515_fw_read_part_file', 'opd2515_fw_free_buf', 'opd2515_gpu_probe',
        'opd2515_agx_static_init', 'opd2515_agx_publish', 'opd2515_agx_withdraw',
        'agx_accelerator_boot', 'opd2515_agx_usbcon_dump', 'opd2515_agx_cpulock',
        'opd2515_agx_get_rt_nc', 'opd2515_agx_set_rt_nc', 'opd2515_dog_init',
        'opd2515_backlight27_probe', 'opd2515_backlight_publish', 'opd2515_backlight_set_screen_off',
        'opd2515_buttons_is_screen_off', 'native_ufs_dpu_map', 'native_ufs_dpu_state',
    }
    required.update('opd2515_dpu_' + name for name in (
        'probe_init', 'direct_start', 'direct_undo', 'flip', 'flushed', 'set_fps', 'get_fps',
        'idle_tick', 'vblank_register', 'vblank_arm', 'vblank_teardown', 'set_backlight'))
    # ArmCpu SPI, DWC3 console and descriptor-close notification live outside these archives.
    local = ('opd2515_', 'agx_', 'fat_', 'qcom_mdt_', 'native_ufs_', 'native_adreno_',
             'native_legacy_panel_off', 'native_touch_report_')
    definitions, imports, duplicates = set(), set(), set()
    for path in (storage, display):
        output = run([llvm / 'llvm-nm', '--extern-only', '--format=posix', path], text=True)
        for line in output.splitlines():
            fields = line.split()
            if len(fields) < 2 or not fields[0].startswith('_') or len(fields[1]) != 1:
                continue
            name, kind = fields[0][1:], fields[1]
            if not name.startswith(local):
                continue
            if kind in ('U', 'w', 'v'):
                imports.add(name)
            else:
                if name in definitions:
                    duplicates.add(name)
                definitions.add(name)
    missing = (required | imports) - definitions
    require(not duplicates and not missing,
            f'Wave 3 archive symbols: missing={sorted(missing)}, duplicates={sorted(duplicates)}')
    return dict(definitions=len(definitions), imports=len(imports), required=len(required),
                missing=[], duplicates=[])


storage_archive = ROOT / 'build/sheng-source-storage/libShengSourceStorage.a'
wave3_symbols = audit_wave3(storage_archive, archive)
print(f'Wave 3 archive symbols: {wave3_symbols}')

sources = [
    Path(__file__).resolve(), panel_script, display_src, support, OUT / 'Opd2515PanelMask.h',
    ROOT / 'drivers/QcomGeniSpi/GeniSpi.h',
    *board_sources, *sorted(KITS.glob('Opd2515*.h')), *sorted((KITS / 'qcom').glob('*.h')),
    hid_src, hid_abi_path, KITS / 'HidInputProbe.cpp', KITS / 'Opd2515TouchProbe.cpp',
    KITS / 'Opd2515InputBridge.cpp', ROOT / 'drivers/QcomGeniSpi/GeniSpi.c',
    ROOT / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp',
    ROOT / 'drivers/GopFramebuffer/NativeLegacyRequest.h',
    ROOT / 'drivers/GopFramebuffer/NativeGOPPresenter.cpp',
    ROOT / 'drivers/GopFramebuffer/NativeGOPWire.h',
    ROOT / 'drivers/GopFramebuffer/NativeHalfCodes.h',
    ROOT / 'drivers/GopFramebuffer/NativeLatchSchedule.h',
    ROOT / 'drivers/GopFramebuffer/NativeScanReturn.h',
    ROOT / 'drivers/GopFramebuffer/NativeSnapshotPin.h',
    ROOT / 'drivers/GopFramebuffer/NativeTimedPresent.h',
    source,
    ROOT / 'scripts' / ABI_PATH.name,
    keystore_source,
    ROOT / 'drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp',
]

(OUT / 'build-report.json').write_text(json.dumps(dict(
    source_sha256={str(p.relative_to(ROOT)): sha(p) for p in sources},
    generated_abi_sha256=sha(OUT / 'OriginalLegacyFramebufferABI.h'),
    kernelcache_sha256=abi['kernelcache_sha256'],
    compiled_object_sha256=sha(obj),
    archive_sha256=sha(archive),
    storage_archive_sha256=sha(storage_archive), wave3_symbols=wave3_symbols,
    bindings={n: hex(v) for n, v in bindings.items()},
    virtual_entries=len(slots),
    owned_entries=owned,
    inherited_native_entries=native,
    original_bindings='fixed-collection-addresses',
    original_instructions_modified=False,
), indent=2) + '\n')
print(f'Built OPD2515 GOP Legacy Display + AppleKeyStoreState ({BUILD}): {len(owned)} owned, {len(native)} native, {len(bindings)} bindings')
