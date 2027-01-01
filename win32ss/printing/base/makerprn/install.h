/*
 * PROJECT:     PawOS print system
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Installs the printer driver of a printer's maker
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#pragma once

#include <pawmaker.h>

#define ENVIRONMENT     L"Windows x64"

int InstallFromInf(PCWSTR pwszInf, PCWSTR pwszModel, PCWSTR pwszHardwareId, PCWSTR pwszPort, PCWSTR pwszName);
int AddMakerPrinter(PCWSTR pwszDriver, PCWSTR pwszPort, PCWSTR pwszName);
int AttachPrinters(PCWSTR pwszOnlyPort);
