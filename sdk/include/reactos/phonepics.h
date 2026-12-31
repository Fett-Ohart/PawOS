/*
 * PROJECT:     PawOS Phone Photos
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How the kit and the photo window find a phone on a cable
 */

#pragma once

/* media/inf/phone.inf has this one too. {4E3A15E8-CD4E-4D8B-BAB8-D7302306BAB7} */
DEFINE_GUID(GUID_DEVINTERFACE_PAWOS_PHONE, 0x4E3A15E8, 0xCD4E, 0x4D8B, 0xBA, 0xB8, 0xD7, 0x30, 0x23, 0x06, 0xBA, 0xB7);

#define PHONEPICS_KEY       L"Software\\PawOS\\Phone Photos"
#define PHONEPICS_NOOPEN    L"DontOpenByItself"     /* DWORD, 1 = leave me alone when a phone is plugged in */
