// SPDX-License-Identifier: MIT
#pragma once
#include <ntddk.h>
NTSTATUS IoCreateDeviceSecure(PDRIVER_OBJECT, ULONG extension, UNICODE_STRING* name, DEVICE_TYPE, ULONG,
                              BOOLEAN exclusive, UNICODE_STRING* sddl, const GUID*, PDEVICE_OBJECT*);
