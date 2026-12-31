/*
 * PROJECT:     ReactOS Printing Stack Marshalling Functions
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Marshalling functions
 * COPYRIGHT:   Copyright 2015-2018 Colin Finck (colin@reactos.org)
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>

#include <marshalling/marshalling.h>

/**
 * @name MarshallDownStructure
 *
 * Prepare a structure for marshalling/serialization by replacing absolute pointer addresses in its fields by relative offsets.
 *
 * @param pStructure
 * Pointer to the structure to operate on.
 *
 * @param pInfo
 * Array of MARSHALLING_INFO elements containing information about the fields of the structure as well as how to modify them.
 * See the documentation on MARSHALLING_INFO for more information.
 * You have to indicate the end of the array by setting the dwOffset field to MAXDWORD.
 *
 * @param cbStructureSize
 * Size in bytes of the structure.
 * This parameter is unused in my implementation.
 *
 * @param bSomeBoolean
 * Unknown boolean value, set to TRUE.
 *
 * @return
 * TRUE if the structure was successfully adjusted, FALSE otherwise.
 */
BOOL WINAPI
MarshallDownStructure(PVOID pStructure, const MARSHALLING_INFO* pInfo, DWORD cbStructureSize, BOOL bSomeBoolean)
{
    // Sanity checks
    if (!pStructure || !pInfo)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    // Loop until we reach an element with offset set to MAXDWORD.
    while (pInfo->dwOffset != MAXDWORD)
    {
        PULONG_PTR pCurrentField = (PULONG_PTR)((PBYTE)pStructure + pInfo->dwOffset);

        if (pInfo->bAdjustAddress && *pCurrentField)
        {
            // Make a relative offset out of the absolute pointer address.
            *pCurrentField -= (ULONG_PTR)pStructure;
        }

        // Advance to the next field description.
        pInfo++;
    }

    return TRUE;
}

/**
 * @name MarshallDownStructuresArray
 *
 * Prepare an array of structures for marshalling/serialization by replacing absolute pointer addresses in its fields by relative offsets.
 *
 * @param pStructuresArray
 * Pointer to the array of structures to operate on.
 *
 * @param cElements
 * Number of array elements.
 *
 * @param pInfo
 * Array of MARSHALLING_INFO elements containing information about the fields of the structure as well as how to modify them.
 * See the documentation on MARSHALLING_INFO for more information.
 * You have to indicate the end of the array by setting the dwOffset field to MAXDWORD.
 *
 * @param cbStructureSize
 * Size in bytes of each structure array element.
 *
 * @param bSomeBoolean
 * Unknown boolean value, set to TRUE.
 *
 * @return
 * TRUE if the array was successfully adjusted, FALSE otherwise.
 */
BOOL WINAPI
MarshallDownStructuresArray(PVOID pStructuresArray, DWORD cElements, const MARSHALLING_INFO* pInfo, DWORD cbStructureSize, BOOL bSomeBoolean)
{
    PBYTE pCurrentElement = pStructuresArray;

    // Call MarshallDownStructure on all array elements given by cElements of cbStructureSize.
    while (cElements--)
    {
        if (!MarshallDownStructure(pCurrentElement, pInfo, cbStructureSize, bSomeBoolean))
            return FALSE;

        // Advance to the next array element.
        pCurrentElement += cbStructureSize;
    }

    return TRUE;
}

#ifndef _WIN64
/** Whether we are a 32-bit program on a 64-bit system, whose spooler sends us its 64-bit structures. */
static BOOL
_IsSpooler64Bit(VOID)
{
    static LONG lState = -1;
    BOOL bWow64;

    if (lState < 0)
        lState = (IsWow64Process(GetCurrentProcess(), &bWow64) && bWow64);

    return lState;
}

/**
 * Turns marshalled 64-bit structures into 32-bit ones, in place, and makes their offsets absolute.
 * pInfo lists all fields in their order, so the 64-bit layout follows from it: pointers take 8 bytes.
 */
static BOOL
_MarshallUpFrom64Bit(DWORD cbSize, PBYTE pArray, DWORD cElements, const MARSHALLING_INFO* pInfo, DWORD cbStructureSize)
{
    const MARSHALLING_INFO* p;
    DWORD cbAlign, cbField, cbMaxAlign = 1, cbSource = 0, i;
    PBYTE pDest, pSource;

    for (p = pInfo; p->dwOffset != MAXDWORD; p++)
    {
        cbAlign = p->bAdjustAddress ? sizeof(ULONG64) : p->cbPerElementSize;
        cbField = p->bAdjustAddress ? sizeof(ULONG64) : p->cbSize;
        cbSource = ((cbSource + cbAlign - 1) & ~(cbAlign - 1)) + cbField;
        cbMaxAlign = max(cbMaxAlign, cbAlign);
    }
    cbSource = (cbSource + cbMaxAlign - 1) & ~(cbMaxAlign - 1);

    // Each field moves towards the beginning, so nothing is overwritten before it was read.
    for (i = 0; i < cElements; i++)
    {
        PBYTE pElement = pArray + i * cbSource;

        pSource = pElement;
        pDest = pArray + i * cbStructureSize;
        cbField = 0;

        for (p = pInfo; p->dwOffset != MAXDWORD; p++)
        {
            cbAlign = p->bAdjustAddress ? sizeof(ULONG64) : p->cbPerElementSize;
            cbField = (cbField + cbAlign - 1) & ~(cbAlign - 1);
            pSource = pElement + cbField;

            if (p->bAdjustAddress)
            {
                ULONG64 ullOffset;
                DWORD dwAddress = 0;

                CopyMemory(&ullOffset, pSource, sizeof(ullOffset));
                if (ullOffset)
                {
                    if (cbSize <= ullOffset)
                    {
                        SetLastError(ERROR_INVALID_DATA);
                        return FALSE;
                    }
                    dwAddress = (DWORD)pElement + (DWORD)ullOffset;
                }
                CopyMemory(pDest + p->dwOffset, &dwAddress, sizeof(dwAddress));
                cbField += sizeof(ULONG64);
            }
            else
            {
                MoveMemory(pDest + p->dwOffset, pSource, p->cbSize);
                cbField += p->cbSize;
            }
        }
    }

    return TRUE;
}
#endif

/**
 * @name MarshallUpStructure
 *
 * Unmarshall/deserialize a structure previuosly marshalled by MarshallDownStructure by replacing relative offsets in its fields
 * by absolute pointer addresses again.
 *
 * @param cbSize
 * Size in bytes of the memory allocated for both the structure and its data.
 * The function will check if all relative offsets are within the bounds given by this size.
 *
 * @param pStructure
 * Pointer to the structure to operate on.
 *
 * @param pInfo
 * Array of MARSHALLING_INFO elements containing information about the fields of the structure as well as how to modify them.
 * See the documentation on MARSHALLING_INFO for more information.
 * You have to indicate the end of the array by setting the dwOffset field to MAXDWORD.
 *
 * @param cbStructureSize
 * Size in bytes of the structure.
 * This parameter is unused in my implementation.
 *
 * @param bSomeBoolean
 * Unknown boolean value, set to TRUE.
 *
 * @return
 * TRUE if the structure was successfully adjusted, FALSE otherwise.
 */
BOOL WINAPI
MarshallUpStructure(DWORD cbSize, PVOID pStructure, const MARSHALLING_INFO* pInfo, DWORD cbStructureSize, BOOL bSomeBoolean)
{
    // Sanity checks
    if (!pStructure || !pInfo)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

#ifndef _WIN64
    if (_IsSpooler64Bit())
        return _MarshallUpFrom64Bit(cbSize, pStructure, 1, pInfo, cbStructureSize);
#endif

    // Loop until we reach an element with offset set to MAXDWORD.
    while (pInfo->dwOffset != MAXDWORD)
    {
        PULONG_PTR pCurrentField = (PULONG_PTR)((PBYTE)pStructure + pInfo->dwOffset);

        if (pInfo->bAdjustAddress && *pCurrentField)
        {
            // Verify that the offset in the current field is within the bounds given by cbSize.
            if (cbSize <= *pCurrentField)
            {
                SetLastError(ERROR_INVALID_DATA);
                return FALSE;
            }

            // Make an absolute pointer address out of the relative offset.
            *pCurrentField += (ULONG_PTR)pStructure;
        }

        // Advance to the next field description.
        pInfo++;
    }

    return TRUE;
}

/**
 * @name MarshallUpStructuresArray
 *
 * Unmarshall/deserialize an array of structures previuosly marshalled by MarshallDownStructuresArray by replacing relative offsets
 * in its fields by absolute pointer addresses again.
 *
 * @param cbSize
 * Size in bytes of the memory allocated for the entire structure array and its data.
 * The function will check if all relative offsets are within the bounds given by this size.
 *
 * @param pStructuresArray
 * Pointer to the array of structures to operate on.
 *
 * @param cElements
 * Number of array elements.
 *
 * @param pInfo
 * Array of MARSHALLING_INFO elements containing information about the fields of the structure as well as how to modify them.
 * See the documentation on MARSHALLING_INFO for more information.
 * You have to indicate the end of the array by setting the dwOffset field to MAXDWORD.
 *
 * @param cbStructureSize
 * Size in bytes of each structure array element.
 *
 * @param bSomeBoolean
 * Unknown boolean value, set to TRUE.
 *
 * @return
 * TRUE if the array was successfully adjusted, FALSE otherwise.
 */
BOOL WINAPI
MarshallUpStructuresArray(DWORD cbSize, PVOID pStructuresArray, DWORD cElements, const MARSHALLING_INFO* pInfo, DWORD cbStructureSize, BOOL bSomeBoolean)
{
    PBYTE pCurrentElement = pStructuresArray;

#ifndef _WIN64
    if (_IsSpooler64Bit())
    {
        if (!pStructuresArray || !pInfo)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }

        return _MarshallUpFrom64Bit(cbSize, pStructuresArray, cElements, pInfo, cbStructureSize);
    }
#endif

    // Call MarshallUpStructure on all array elements given by cElements of cbStructureSize.
    while (cElements--)
    {
        if (!MarshallUpStructure(cbSize, pCurrentElement, pInfo, cbStructureSize, bSomeBoolean))
            return FALSE;

        // Advance to the next array element.
        pCurrentElement += cbStructureSize;
    }

    return TRUE;
}
