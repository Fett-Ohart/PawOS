/*
 * PROJECT:     PawOS mscms
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Vista questions about which color profile belongs to a device
 *
 * We don't keep profiles for devices yet, so the answer is what Windows says about a screen
 * nobody ever gave a profile: "none". Programs then use standard colors (sRGB).
 * These used to be stubs that crash the program that asks (GIMP).
 */

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "wingdi.h"
#include "icm.h"

#ifndef ERROR_PROFILE_NOT_ASSOCIATED_WITH_DEVICE
#define ERROR_PROFILE_NOT_ASSOCIATED_WITH_DEVICE 2015
#endif

static BOOL no_profile( void )
{
    SetLastError( ERROR_PROFILE_NOT_ASSOCIATED_WITH_DEVICE );
    return FALSE;
}

static BOOL not_supported( void )
{
    SetLastError( ERROR_NOT_SUPPORTED );
    return FALSE;
}

BOOL WINAPI WcsGetDefaultColorProfileSize( WCS_PROFILE_MANAGEMENT_SCOPE scope, const WCHAR *device,
                                           DWORD type, DWORD subtype, DWORD id, DWORD *size )
{
    if (!size)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    *size = 0;
    return no_profile();
}

BOOL WINAPI WcsGetDefaultColorProfile( WCS_PROFILE_MANAGEMENT_SCOPE scope, const WCHAR *device,
                                       DWORD type, DWORD subtype, DWORD id, DWORD size, WCHAR *name )
{
    if (!name || size < sizeof(WCHAR))
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    name[0] = 0;
    return no_profile();
}

BOOL WINAPI WcsGetDefaultRenderingIntent( WCS_PROFILE_MANAGEMENT_SCOPE scope, DWORD *intent )
{
    if (!intent)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    *intent = INTENT_PERCEPTUAL;
    return TRUE;
}

BOOL WINAPI WcsGetCalibrationManagementState( BOOL *enabled )
{
    if (!enabled)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    *enabled = FALSE;
    return TRUE;
}

BOOL WINAPI WcsEnumColorProfiles( WCS_PROFILE_MANAGEMENT_SCOPE scope, ENUMTYPEW *record, BYTE *buffer,
                                  DWORD size, DWORD *count )
{
    if (count) *count = 0;
    return not_supported();
}

BOOL WINAPI WcsAssociateColorProfileWithDevice( WCS_PROFILE_MANAGEMENT_SCOPE scope, const WCHAR *profile,
                                                const WCHAR *device )
{
    return not_supported();
}

BOOL WINAPI WcsDisassociateColorProfileFromDevice( WCS_PROFILE_MANAGEMENT_SCOPE scope, const WCHAR *profile,
                                                   const WCHAR *device )
{
    return no_profile();
}

BOOL WINAPI WcsSetDefaultColorProfile( WCS_PROFILE_MANAGEMENT_SCOPE scope, const WCHAR *device,
                                       DWORD type, DWORD subtype, DWORD id, const WCHAR *profile )
{
    return not_supported();
}

BOOL WINAPI WcsSetDefaultRenderingIntent( WCS_PROFILE_MANAGEMENT_SCOPE scope, DWORD intent )
{
    return not_supported();
}

BOOL WINAPI WcsSetCalibrationManagementState( BOOL enable )
{
    return enable ? not_supported() : TRUE;
}

BOOL WINAPI WcsSetUsePerUserProfiles( const WCHAR *device, DWORD device_class, BOOL use )
{
    return not_supported();
}
