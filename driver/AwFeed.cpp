// SPDX-License-Identifier: MIT
#include "AwFeed.h"
#include "shared/AwProtocol.h"
#include "shared/AwSample.h"
#include <wdmsec.h>
namespace {
// The feed device exists only while an audio adapter does. Windows keeps a driver in
// memory for as long as it owns any device, so one that outlived the adapter would stop
// an upgrade from replacing audiowire.sys without a restart.
// A handle left open keeps an old device alive after it is deleted, so requests are told
// apart by device type, a private value that no PortCls device has, and not by `device`.
constexpr DEVICE_TYPE kFeedType = 0xA1D0;
struct Feed {
    LONG owned; // one handle at a time
};
PDEVICE_OBJECT device = nullptr; // the current one; null while there is none
ULONG adapters = 0;              // guarded by lifetime, like creating and deleting `device`
KEVENT lifetime;
UNICODE_STRING link;
PDRIVER_DISPATCH previous[IRP_MJ_MAXIMUM_FUNCTION + 1]{};
KSPIN_LOCK lock;
SHORT samples[AW_RING_SAMPLES]{};
ULONG readPosition = 0, writePosition = 0, queued = 0;
ULONGLONG underruns = 0, overruns = 0;
bool primed = false;
SHORT lastSample = 0;
constexpr ULONG kTargetMin = 960;   // 20 ms pre-buffer before streaming
constexpr ULONG kTargetTrim = 1920; // 40 ms target when trimming excess buffered audio
constexpr ULONG kMaxQueued = 2880;  // 60 ms cap prevents 200 ms stale backlog
const GUID deviceClass = {0x8a509e6c, 0x42e1, 0x4b19, {0x9e, 0xcb, 0x74, 0xb1, 0x63, 0x14, 0x31, 0x51}};
void reset() {
    KIRQL old;
    KeAcquireSpinLock(&lock, &old);
    readPosition = writePosition = queued = 0;
    primed = false;
    lastSample = 0;
    RtlZeroMemory(samples, sizeof(samples));
    KeReleaseSpinLock(&lock, old);
}
NTSTATUS complete(PIRP irp, NTSTATUS status, ULONG_PTR bytes = 0) {
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = bytes;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}
NTSTATUS dispatch(PDEVICE_OBJECT object, PIRP irp) {
    auto stack = IoGetCurrentIrpStackLocation(irp);
    if (object->DeviceType != kFeedType)
        return previous[stack->MajorFunction](object, irp);
    auto feed = static_cast<Feed*>(object->DeviceExtension);
    const bool current = object == device;
    switch (stack->MajorFunction) {
    case IRP_MJ_CREATE:
        if (!current)
            return complete(irp, STATUS_DEVICE_REMOVED);
        if (InterlockedCompareExchange(&feed->owned, 1, 0))
            return complete(irp, STATUS_SHARING_VIOLATION);
        reset();
        return complete(irp, STATUS_SUCCESS);
    case IRP_MJ_CLEANUP:
        if (current)
            reset();
        return complete(irp, STATUS_SUCCESS);
    case IRP_MJ_CLOSE:
        if (current)
            reset();
        InterlockedExchange(&feed->owned, 0);
        return complete(irp, STATUS_SUCCESS);
    case IRP_MJ_DEVICE_CONTROL: {
        if (!current) // makes the app close its handle and look for the new device
            return complete(irp, STATUS_DEVICE_REMOVED);
        const ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
        if (code == IOCTL_AUDIOWIRE_RESET) {
            reset();
            return complete(irp, STATUS_SUCCESS);
        }
        if (code == IOCTL_AUDIOWIRE_WRITE) {
            if (stack->Parameters.DeviceIoControl.InputBufferLength != sizeof(AW_AUDIO_BLOCK) ||
                !irp->AssociatedIrp.SystemBuffer)
                return complete(irp, STATUS_INVALID_PARAMETER);
            const auto block = static_cast<AW_AUDIO_BLOCK*>(irp->AssociatedIrp.SystemBuffer);
            if (block->version != AW_ABI_VERSION || block->count > AW_BLOCK_SAMPLES)
                return complete(irp, STATUS_INVALID_PARAMETER);
            KIRQL old;
            KeAcquireSpinLock(&lock, &old);
            if (block->count > AW_RING_SAMPLES - queued) {
                ++overruns;
                const ULONG drop = block->count - (AW_RING_SAMPLES - queued);
                readPosition = (readPosition + drop) % AW_RING_SAMPLES;
                queued -= drop;
            }
            for (ULONG i = 0; i < block->count; ++i) {
                samples[writePosition] = block->samples[i];
                writePosition = (writePosition + 1) % AW_RING_SAMPLES;
            }
            queued += block->count;
            if (queued > kMaxQueued) {
                const ULONG drop = queued - kTargetTrim;
                readPosition = (readPosition + drop) % AW_RING_SAMPLES;
                queued -= drop;
                if (primed)
                    ++overruns;
            }
            KeReleaseSpinLock(&lock, old);
            return complete(irp, STATUS_SUCCESS);
        }
        if (code == IOCTL_AUDIOWIRE_STATS) {
            if (stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(AW_STATS) ||
                !irp->AssociatedIrp.SystemBuffer)
                return complete(irp, STATUS_BUFFER_TOO_SMALL);
            auto stats = static_cast<AW_STATS*>(irp->AssociatedIrp.SystemBuffer);
            RtlZeroMemory(stats, sizeof(*stats));
            KIRQL old;
            KeAcquireSpinLock(&lock, &old);
            stats->version = AW_ABI_VERSION;
            stats->queued = queued;
            stats->underruns = underruns;
            stats->overruns = overruns;
            KeReleaseSpinLock(&lock, old);
            return complete(irp, STATUS_SUCCESS, sizeof(*stats));
        }
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST);
    }
    default:
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST);
    }
}

NTSTATUS create(PDRIVER_OBJECT driver) {
    UNICODE_STRING name, sddl;
    RtlInitUnicodeString(&name, L"\\Device\\AudioWireFeed");
    RtlInitUnicodeString(&link, L"\\DosDevices\\AudioWireFeed");
    RtlInitUnicodeString(&sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)");
    PDEVICE_OBJECT created = nullptr;
    NTSTATUS status = IoCreateDeviceSecure(driver, sizeof(Feed), &name, kFeedType, FILE_DEVICE_SECURE_OPEN,
                                           FALSE, &sddl, &deviceClass, &created);
    if (!NT_SUCCESS(status))
        return status;
    created->Flags |= DO_BUFFERED_IO;
    status = IoCreateSymbolicLink(&link, &name);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(created);
        return status;
    }
    reset();
    InterlockedExchangePointer(reinterpret_cast<PVOID volatile*>(&device), created);
    created->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
void destroy() {
    auto old = static_cast<PDEVICE_OBJECT>(
        InterlockedExchangePointer(reinterpret_cast<PVOID volatile*>(&device), nullptr));
    IoDeleteSymbolicLink(&link);
    // The app writes every 10 ms and closes its handle when a write fails. Give it a
    // moment: a handle that is still open keeps the driver loaded. One that stays open
    // is safe, as Windows then deletes the device when it is closed.
    auto feed = static_cast<Feed*>(old->DeviceExtension);
    LARGE_INTEGER wait;
    wait.QuadPart = -20 * 10000; // 20 ms
    for (int i = 0; i < 25 && InterlockedCompareExchange(&feed->owned, 0, 0); ++i)
        KeDelayExecutionThread(KernelMode, FALSE, &wait);
    IoDeleteDevice(old);
}
} // namespace
void AwFeedInitialize(PDRIVER_OBJECT driver) {
    KeInitializeSpinLock(&lock);
    KeInitializeEvent(&lifetime, SynchronizationEvent, TRUE);
    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i)
        previous[i] = driver->MajorFunction[i];
    const UCHAR majors[] = {IRP_MJ_CREATE, IRP_MJ_CLOSE, IRP_MJ_CLEANUP, IRP_MJ_DEVICE_CONTROL};
    for (auto major : majors)
        driver->MajorFunction[major] = dispatch;
}
NTSTATUS AwFeedAddAdapter(PDRIVER_OBJECT driver) {
    KeWaitForSingleObject(&lifetime, Executive, KernelMode, FALSE, nullptr);
    const NTSTATUS status = adapters ? STATUS_SUCCESS : create(driver);
    if (NT_SUCCESS(status))
        ++adapters;
    KeSetEvent(&lifetime, IO_NO_INCREMENT, FALSE);
    return status;
}
void AwFeedRemoveAdapter() {
    KeWaitForSingleObject(&lifetime, Executive, KernelMode, FALSE, nullptr);
    if (adapters && --adapters == 0)
        destroy();
    KeSetEvent(&lifetime, IO_NO_INCREMENT, FALSE);
}
void AwFeedRead(PUCHAR output, ULONG bytes, PWAVEFORMATEXTENSIBLE format) {
    RtlZeroMemory(output, bytes);
    const ULONG block = format->Format.nBlockAlign, channels = format->Format.nChannels;
    if (!block || channels < 1 || channels > 2 || format->Format.nSamplesPerSec != AW_SAMPLE_RATE)
        return;
    const ULONG width = format->Format.wBitsPerSample / 8;
    const bool floating = IsEqualGUID(format->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != FALSE;
    if ((width != 2 && width != 4) || block != channels * width)
        return;
    KIRQL old;
    KeAcquireSpinLock(&lock, &old);
    const ULONG frames = bytes / block;
    if (!primed) {
        if (queued < kTargetMin) {
            KeReleaseSpinLock(&lock, old);
            return;
        }
        primed = true;
    }
    bool missed = false;
    ULONG fadeStartFrame = 0;
    SHORT fadeFrom = 0;
    ULONG fadeLen = 0;
    for (ULONG frame = 0; frame < frames; ++frame) {
        SHORT value = 0;
        if (queued) {
            value = samples[readPosition];
            readPosition = (readPosition + 1) % AW_RING_SAMPLES;
            --queued;
            lastSample = value;
        } else {
            if (!missed) {
                missed = true;
                fadeStartFrame = frame;
                fadeFrom = lastSample;
                const ULONG remaining = frames - frame;
                fadeLen = remaining < 32 ? remaining : 32;
                lastSample = 0;
            }
            const ULONG k = frame - fadeStartFrame;
            if (fadeFrom != 0 && fadeLen > 0 && k < fadeLen) {
                value = static_cast<SHORT>(
                    (static_cast<LONG>(fadeFrom) * static_cast<LONG>(fadeLen - 1 - k)) /
                    static_cast<LONG>(fadeLen));
            }
        }
        for (ULONG ch = 0; ch < channels; ++ch) {
            auto target = output + frame * block + ch * width;
            if (width == 2)
                RtlCopyMemory(target, &value, 2);
            else {
                ULONG encoded = floating ? AwPcm16ToFloatBits(value)
                                         : static_cast<ULONG>(static_cast<LONG>(value) * 65536);
                RtlCopyMemory(target, &encoded, 4);
            }
        }
    }
    if (missed) {
        primed = false;
        ++underruns;
    }
    KeReleaseSpinLock(&lock, old);
}
