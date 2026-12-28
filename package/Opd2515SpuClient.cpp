// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-kernel AppleSPULib ('ashd') user client for CoreMotion CLOrientationNotifier above the
// orientation HID service (0x0020/0x8a). Handles selectors 4 (open), 5 (close), and 6 (command:
// returns the 10-byte last-orientation reply and replays the current orientation event).
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOLib.h>
#include <string.h>

extern "C" void proc_selfname(char *buf, int size);
extern "C" void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
extern "C" int  opd2515_hid_orientation_last(uint8_t reply[9]);
extern "C" void opd2515_hid_orientation_replay(void);

class Opd2515SpuClient : public IOUserClient {
    OSDeclareDefaultStructors(Opd2515SpuClient)
public:
    IOReturn clientClose() override {
        terminate();
        return kIOReturnSuccess;
    }

    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *, OSObject *, void *) override {
        uint32_t word = 0u;
        if (args->structureInput && args->structureInputSize > 0u) {
            const uint32_t n = args->structureInputSize < 4u ? args->structureInputSize : 4u;
            memcpy(&word, args->structureInput, n);
        }
        const uint32_t room = args->structureOutput ? args->structureOutputSize : 0u;

        static uint32_t sLogged = 0u;
        if (__atomic_fetch_add(&sLogged, 1u, __ATOMIC_RELAXED) < 24u) {
            char name[20] = {};
            proc_selfname(name, static_cast<int>(sizeof(name)));
            sm8845_usbcon_printf("[sns-spu] %s sel=%u in=%u(%#x) out=%u\r\n",
                                 name, selector, args->structureInputSize, word,
                                 args->structureOutputSize);
        }
        if (args->structureOutput && args->structureOutputSize > 0u) {
            bzero(args->structureOutput, args->structureOutputSize);
        }
        args->scalarOutputCount = 0u;
        args->structureOutputSize = 0u;

        if (selector < 4u || selector > 6u) return kIOReturnUnsupported;
        if (selector == 6u) {
            uint8_t last[9] = {};
            if (args->structureInputSize == 1u && room >= 10u && opd2515_hid_orientation_last(last)) {
                uint8_t *out = static_cast<uint8_t *>(args->structureOutput);
                out[0] = static_cast<uint8_t>(word);
                memcpy(out + 1, last, sizeof(last));
                args->structureOutputSize = 10u;
            }
            opd2515_hid_orientation_replay();
        }
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(Opd2515SpuClient, IOUserClient)

extern "C" IOReturn opd2515_spu_client_open(IOService *provider, task_t task, void *security,
                                            UInt32 type, OSDictionary *properties,
                                            IOUserClient **handler) {
    Opd2515SpuClient *client = OSTypeAlloc(Opd2515SpuClient);
    if (!client) return kIOReturnNoMemory;
    if (!client->initWithTask(task, security, type, properties) || !client->attach(provider)) {
        client->release();
        return kIOReturnError;
    }
    if (!client->start(provider)) {
        client->detach(provider);
        client->release();
        return kIOReturnError;
    }
    *handler = client;
    return kIOReturnSuccess;
}
