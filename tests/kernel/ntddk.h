// SPDX-License-Identifier: MIT
#pragma once
// Just enough of the Windows kernel for driver/AwFeed.cpp to run in a normal test program.
// Devices and handles follow the I/O manager's rules: a deleted device cannot be opened
// again but lives until its last handle closes. DriverFeedTests.cpp has the other half.
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <winioctl.h>
#include <ntstatus.h>
#include <winternl.h>
#define NT_SUCCESS(status) (((NTSTATUS)(status)) >= 0)
#define IRP_MJ_CREATE 0x00
#define IRP_MJ_CLOSE 0x02
#define IRP_MJ_READ 0x03
#define IRP_MJ_DEVICE_CONTROL 0x0e
#define IRP_MJ_CLEANUP 0x12
#define IRP_MJ_MAXIMUM_FUNCTION 0x1b
#define DO_BUFFERED_IO 0x4
#define DO_DEVICE_INITIALIZING 0x80
#define FILE_DEVICE_SECURE_OPEN 0x100
#define IO_NO_INCREMENT 0
using KIRQL = UCHAR;
struct KEVENT {
    bool signalled;
};
enum { SynchronizationEvent, Executive, KernelMode };
struct DEVICE_OBJECT {
    ULONG Flags;
    DEVICE_TYPE DeviceType;
    PVOID DeviceExtension;
    int handles;
    bool deleted;
};
using PDEVICE_OBJECT = DEVICE_OBJECT*;
struct IO_STACK_LOCATION {
    UCHAR MajorFunction;
    struct {
        struct {
            ULONG IoControlCode, InputBufferLength, OutputBufferLength;
        } DeviceIoControl;
    } Parameters;
};
struct IRP {
    struct {
        NTSTATUS Status;
        ULONG_PTR Information;
    } IoStatus;
    struct {
        PVOID SystemBuffer;
    } AssociatedIrp;
    IO_STACK_LOCATION stack;
    int completed;
};
using PIRP = IRP*;
using PDRIVER_DISPATCH = NTSTATUS (*)(PDEVICE_OBJECT, PIRP);
struct DRIVER_OBJECT {
    PDRIVER_DISPATCH MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
};
using PDRIVER_OBJECT = DRIVER_OBJECT*;
inline IO_STACK_LOCATION* IoGetCurrentIrpStackLocation(PIRP irp) {
    return &irp->stack;
}
void IoCompleteRequest(PIRP, int);
NTSTATUS IoCreateSymbolicLink(UNICODE_STRING*, UNICODE_STRING*);
NTSTATUS IoDeleteSymbolicLink(UNICODE_STRING*);
void IoDeleteDevice(PDEVICE_OBJECT);
void KeInitializeSpinLock(KSPIN_LOCK*);
void KeAcquireSpinLock(KSPIN_LOCK*, KIRQL*);
void KeReleaseSpinLock(KSPIN_LOCK*, KIRQL);
void KeInitializeEvent(KEVENT*, int type, BOOLEAN signalled);
LONG KeSetEvent(KEVENT*, int, BOOLEAN);
NTSTATUS KeWaitForSingleObject(KEVENT*, int, int, BOOLEAN, LARGE_INTEGER*);
NTSTATUS KeDelayExecutionThread(int, BOOLEAN, LARGE_INTEGER*);
