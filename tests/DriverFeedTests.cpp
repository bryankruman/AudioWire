// SPDX-License-Identifier: MIT
// Runs the driver's microphone feed (driver/AwFeed.cpp) against a stand-in for the kernel:
// that its device comes and goes with the audio adapter, so Windows can unload the driver,
// and that audio still gets through afterwards. It cannot show that the real driver loads
// or is safe; that takes a virtual machine (docs/DEVICE_VALIDATION.md).
#include "driver/AwFeed.h"
#include "driver/shared/AwProtocol.h"
#include <wdmsec.h>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <vector>
namespace {
int checks = 0;
void check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        std::exit(1);
    }
}
std::vector<PDEVICE_OBJECT> devices; // what would keep the driver in memory
bool linked = false, refuseDevice = false, refuseLink = false;
int waits = 0, portcls = 0;
std::function<void()> whileWaiting;
void release(PDEVICE_OBJECT device) {
    if (!device->deleted || device->handles)
        return;
    for (auto it = devices.begin(); it != devices.end(); ++it)
        if (*it == device) {
            devices.erase(it);
            std::free(device->DeviceExtension);
            delete device;
            return;
        }
}
} // namespace

void IoCompleteRequest(PIRP irp, int) {
    ++irp->completed;
}
NTSTATUS IoCreateDeviceSecure(PDRIVER_OBJECT, ULONG extension, UNICODE_STRING*, DEVICE_TYPE type, ULONG,
                              BOOLEAN, UNICODE_STRING*, const GUID*, PDEVICE_OBJECT* created) {
    if (refuseDevice)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (auto device : devices)
        if (!device->deleted && device->DeviceType == type)
            return STATUS_OBJECT_NAME_COLLISION;
    *created = new DEVICE_OBJECT{DO_DEVICE_INITIALIZING, type, std::calloc(1, extension), 0, false};
    devices.push_back(*created);
    return STATUS_SUCCESS;
}
NTSTATUS IoCreateSymbolicLink(UNICODE_STRING*, UNICODE_STRING*) {
    if (refuseLink || linked)
        return STATUS_OBJECT_NAME_COLLISION;
    linked = true;
    return STATUS_SUCCESS;
}
NTSTATUS IoDeleteSymbolicLink(UNICODE_STRING*) {
    linked = false;
    return STATUS_SUCCESS;
}
void IoDeleteDevice(PDEVICE_OBJECT device) {
    check(!device->deleted, "a device is deleted once");
    device->deleted = true;
    release(device);
}
void KeInitializeSpinLock(KSPIN_LOCK* lock) {
    *lock = 0;
}
void KeAcquireSpinLock(KSPIN_LOCK* lock, KIRQL*) {
    check(!*lock, "the spin lock is not taken twice");
    *lock = 1;
}
void KeReleaseSpinLock(KSPIN_LOCK* lock, KIRQL) {
    check(*lock != 0, "the spin lock is held when released");
    *lock = 0;
}
void KeInitializeEvent(KEVENT* event, int, BOOLEAN signalled) {
    event->signalled = signalled != FALSE;
}
LONG KeSetEvent(KEVENT* event, int, BOOLEAN) {
    event->signalled = true;
    return 0;
}
NTSTATUS KeWaitForSingleObject(KEVENT* event, int, int, BOOLEAN, LARGE_INTEGER*) {
    check(event->signalled, "nothing waits for ever");
    event->signalled = false;
    return STATUS_SUCCESS;
}
NTSTATUS KeDelayExecutionThread(int, BOOLEAN, LARGE_INTEGER*) {
    ++waits;
    if (whileWaiting)
        whileWaiting();
    return STATUS_SUCCESS;
}

namespace {
DRIVER_OBJECT driver{};
NTSTATUS send(PDEVICE_OBJECT device, UCHAR major, ULONG code = 0, void* data = nullptr, ULONG in = 0,
              ULONG out = 0) {
    IRP irp{};
    irp.stack.MajorFunction = major;
    irp.stack.Parameters.DeviceIoControl = {code, in, out};
    irp.AssociatedIrp.SystemBuffer = data;
    const NTSTATUS status = driver.MajorFunction[major](device, &irp);
    check(irp.completed == 1 && irp.IoStatus.Status == status, "each request is completed once");
    return status;
}
PDEVICE_OBJECT current() {
    for (auto device : devices)
        if (!device->deleted)
            return device;
    return nullptr;
}
NTSTATUS open(PDEVICE_OBJECT device) {
    check(linked && device && !(device->Flags & DO_DEVICE_INITIALIZING), "the device can be opened");
    const NTSTATUS status = send(device, IRP_MJ_CREATE);
    if (NT_SUCCESS(status))
        ++device->handles;
    return status;
}
void close(PDEVICE_OBJECT device) {
    send(device, IRP_MJ_CLEANUP);
    send(device, IRP_MJ_CLOSE);
    --device->handles;
    release(device);
}
NTSTATUS write(PDEVICE_OBJECT device, short value) {
    AW_AUDIO_BLOCK block{AW_ABI_VERSION, AW_BLOCK_SAMPLES, {}};
    for (auto& sample : block.samples)
        sample = value;
    return send(device, IRP_MJ_DEVICE_CONTROL, IOCTL_AUDIOWIRE_WRITE, &block, sizeof(block));
}
AW_STATS statistics(PDEVICE_OBJECT device) {
    AW_STATS stats{};
    check(NT_SUCCESS(send(device, IRP_MJ_DEVICE_CONTROL, IOCTL_AUDIOWIRE_STATS, &stats, 0, sizeof(stats))),
          "statistics can be read");
    return stats;
}
unsigned int queued(PDEVICE_OBJECT device) {
    return statistics(device).queued;
}
short read() {
    WAVEFORMATEXTENSIBLE format{};
    format.Format.nChannels = 1;
    format.Format.nBlockAlign = 2;
    format.Format.wBitsPerSample = 16;
    format.Format.nSamplesPerSec = AW_SAMPLE_RATE;
    short samples[480]{};
    AwFeedRead(reinterpret_cast<PUCHAR>(samples), sizeof(samples), &format);
    return samples[479];
}
} // namespace

int main() {
    for (auto& entry : driver.MajorFunction)
        entry = [](PDEVICE_OBJECT, PIRP irp) -> NTSTATUS {
            ++portcls;
            ++irp->completed;
            return irp->IoStatus.Status = STATUS_SUCCESS;
        };
    AwFeedInitialize(&driver);
    check(devices.empty() && !linked, "loading the driver creates no device");
    check(read() == 0, "the microphone is silent without a feed");

    check(NT_SUCCESS(AwFeedAddAdapter(&driver)) && devices.size() == 1, "an adapter brings the device");
    auto first = current();
    check(NT_SUCCESS(open(first)), "the app opens the device");
    check(open(first) == STATUS_SHARING_VIOLATION, "only one program can feed the microphone");
    check(NT_SUCCESS(write(first, 1000)) && NT_SUCCESS(write(first, 1000)), "audio is accepted");
    check(queued(first) == 960 && read() == 1000, "audio reaches the microphone");
    // The Windows app continues feeding silence when nothing is recording.
    // Contrast steady capture with a consumer that stops after it was primed.
    const auto before = statistics(first);
    for (int tick = 0; tick < 1000; ++tick)
        check(NT_SUCCESS(write(first, 1000)) && read() == 1000, "continuous microphone audio");
    const auto active = statistics(first);
    check(active.overruns == before.overruns && active.underruns == before.underruns,
          "matched clocks have no microphone overruns or underruns");
    for (int tick = 0; tick < 1000; ++tick)
        check(NT_SUCCESS(write(first, 0)), "idle writer");
    const auto idle = statistics(first);
    check(idle.overruns > active.overruns && idle.queued <= 2880, "idle trims counted after capture stops");
    std::printf("10 s microphone overrun deltas: active %llu, idle after recording %llu\n",
                static_cast<unsigned long long>(active.overruns - before.overruns),
                static_cast<unsigned long long>(idle.overruns - active.overruns));
    DEVICE_OBJECT adapter{0, FILE_DEVICE_KS, nullptr, 0, false};
    send(&adapter, IRP_MJ_CREATE);
    send(&adapter, IRP_MJ_DEVICE_CONTROL);
    check(portcls == 2, "requests for the audio adapter still go to PortCls");

    check(NT_SUCCESS(AwFeedAddAdapter(&driver)) && devices.size() == 1, "a second adapter shares it");
    AwFeedRemoveAdapter();
    check(current() == first && NT_SUCCESS(write(first, 1)), "it stays while an adapter is left");
    close(first);
    AwFeedRemoveAdapter();
    check(devices.empty() && !linked && waits == 0, "the last adapter takes the device with it");

    // The app has the device open when an upgrade removes the adapter.
    check(NT_SUCCESS(AwFeedAddAdapter(&driver)), "the adapter returns");
    auto second = current();
    check(NT_SUCCESS(open(second)), "the app opens the new device");
    whileWaiting = [&] {
        check(write(second, 1) == STATUS_DEVICE_REMOVED, "writes fail during removal");
        close(second);
    };
    AwFeedRemoveAdapter();
    check(devices.empty() && waits == 1, "the app lets go and nothing keeps the driver loaded");

    // A program that never lets go.
    whileWaiting = nullptr;
    waits = 0;
    check(NT_SUCCESS(AwFeedAddAdapter(&driver)), "the adapter returns again");
    auto stuck = current();
    check(NT_SUCCESS(open(stuck)), "a program opens the device");
    AwFeedRemoveAdapter();
    check(waits > 0 && waits <= 50 && devices.size() == 1 && !linked, "removal gives up waiting");
    check(NT_SUCCESS(AwFeedAddAdapter(&driver)) && devices.size() == 2, "a new device sits beside it");
    auto third = current();
    check(third != stuck && NT_SUCCESS(open(third)), "the app can open the new one");
    check(NT_SUCCESS(write(third, 500)) && NT_SUCCESS(write(third, 500)), "and feed it");
    check(write(stuck, 9) == STATUS_DEVICE_REMOVED, "the old handle is refused");
    close(stuck);
    check(portcls == 2, "a removed feed device never reaches PortCls");
    check(devices.size() == 1 && queued(third) == 960 && read() == 500, "closing it leaves the audio alone");
    check(open(third) == STATUS_SHARING_VIOLATION, "and leaves the new device owned");
    close(third);
    AwFeedRemoveAdapter();
    check(devices.empty(), "all devices are gone");

    refuseLink = true;
    check(!NT_SUCCESS(AwFeedAddAdapter(&driver)) && devices.empty(), "a failed start leaves nothing");
    refuseLink = false;
    refuseDevice = true;
    check(!NT_SUCCESS(AwFeedAddAdapter(&driver)) && devices.empty(), "nor when the device is refused");
    refuseDevice = false;
    check(NT_SUCCESS(AwFeedAddAdapter(&driver)), "and can be tried again");
    AwFeedRemoveAdapter();
    check(devices.empty() && !linked, "everything is released at the end");
    std::printf("%d driver feed checks passed\n", checks);
}
