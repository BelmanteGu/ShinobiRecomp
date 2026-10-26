// Services Odyssey touches that a PC or phone has no use for, answered at the API level (docs/nvn/ODYSSEY.md):
//   nn::nfp    amiibo: no reader. Initialize works, ListDevices finds none, so the game's NfpDirector idles.
//   nn::prepo  play reports to the console's history: accepted and dropped.
// Wonder uses none of these. The recompiled SDK code behind them would talk to services we do not have (the stub
// service answers every command with success and no data, so its callers read null shared memory).
#include <cstring>

#include <nx/runtime.h>

namespace nx {

namespace {

void ok(CPU& c) { c.x[0] = 0; }

// Result ListDevices(DeviceHandle* out, int* count, int max): none.
void list_devices(CPU& c) {
    if (c.x[1]) st<int32_t>(c.x[1], 0);
    c.x[0] = 0;
}

}  // namespace

NX_HLE("_ZN2nn3nfp10InitializeEv", ok);
NX_HLE("_ZN2nn3nfp8FinalizeEv", ok);
NX_HLE("_ZN2nn3nfp11ListDevicesEPNS0_12DeviceHandleEPii", list_devices);
NX_HLE("_ZN2nn3nfp14GetDeviceStateERKNS0_12DeviceHandleE", ok);  // DeviceState 0
NX_HLE("_ZN2nn3nfp10GetTagInfoEPNS0_7TagInfoERKNS0_12DeviceHandleE", ok);
NX_HLE("_ZN2nn3nfp12GetModelInfoEPNS0_9ModelInfoERKNS0_12DeviceHandleE", ok);
NX_HLE("_ZN2nn3nfp13StopDetectionERKNS0_12DeviceHandleE", ok);
NX_HLE("_ZN2nn3nfp14StartDetectionERKNS0_12DeviceHandleE", ok);
NX_HLE("_ZN2nn3nfp19AttachActivateEventEPNS_2os15SystemEventTypeERKNS0_12DeviceHandleE", ok);
NX_HLE("_ZN2nn3nfp21AttachDeactivateEventEPNS_2os15SystemEventTypeERKNS0_12DeviceHandleE", ok);
NX_HLE("_ZN2nn3nfp5MountERKNS0_12DeviceHandleENS0_9ModelTypeENS0_11MountTargetE", ok);
NX_HLE("_ZN2nn3nfp7UnmountERKNS0_12DeviceHandleE", ok);
NX_HLE("_ZN2nn3nfp9GetNpadIdEPjRKNS0_12DeviceHandleE", ok);

NX_HLE("_ZN2nn5prepo10PlayReport3AddEPKcd", ok);
NX_HLE("_ZN2nn5prepo10PlayReport3AddEPKcl", ok);
NX_HLE("_ZN2nn5prepo10PlayReport4SaveERKNS_7account3UidE", ok);
NX_HLE("_ZN2nn5prepo10PlayReport9SetBufferEPvm", ok);
NX_HLE("_ZN2nn5prepo10PlayReportC1EPKc", ok);

}  // namespace nx
