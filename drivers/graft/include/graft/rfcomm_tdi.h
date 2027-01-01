/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     What wshbth.dll and the Bluetooth driver share about \Device\RfComm
 */
#pragma once
#define RFCOMM_DEVICE L"\\Device\\RfComm"
#define IOCTL_RFCOMM_SECURE 0x00120E00 /* CTL_CODE(FILE_DEVICE_NETWORK, 0x380, METHOD_BUFFERED, FILE_ANY_ACCESS), on a bound address: only paired and encrypted */
