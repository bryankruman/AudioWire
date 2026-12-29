// SPDX-License-Identifier: MIT
#pragma once
#include <ntddk.h>
#include <portcls.h>
// DriverEntry, after PortCls has set its dispatch routines. Creates no device.
void AwFeedInitialize(PDRIVER_OBJECT);
// One call each for every adapter that is added and removed, at PASSIVE_LEVEL. The first
// creates the device the app writes to and the last deletes it.
NTSTATUS AwFeedAddAdapter(PDRIVER_OBJECT);
void AwFeedRemoveAdapter();
void AwFeedRead(PUCHAR output, ULONG bytes, PWAVEFORMATEXTENSIBLE format);
