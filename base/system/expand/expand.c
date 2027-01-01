/*
 * Copyright 1997 Victor Schneider
 * Copyright 2002 Alexandre Julliard
 * Copyright 2007 Hans Leidekker
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#define WIN32_LEAN_AND_MEAN

#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <lzexpand.h>
#include <setupapi.h>
#include <shlwapi.h>

static const WCHAR *program = L"expand";

/* What to do with a cabinet, and what came of it */
struct job
{
    const WCHAR *source;
    const WCHAR *pattern;       /* -F: */
    const WCHAR *target;
    BOOL target_is_dir;
    BOOL list;                  /* -D */
    BOOL count;                 /* only count what fits */
    UINT files;
    BOOL failed;
};

static void print( HANDLE out, const WCHAR *format, ... )
{
    WCHAR text[2048];
    char bytes[4096];
    va_list va;
    DWORD written;
    int len;

    va_start( va, format );
    _vsnwprintf( text, ARRAYSIZE(text), format, va );
    va_end( va );
    text[ARRAYSIZE(text) - 1] = 0;

    if (WriteConsoleW( out, text, lstrlenW( text ), &written, NULL )) return;
    len = WideCharToMultiByte( CP_OEMCP, 0, text, -1, bytes, sizeof(bytes), NULL, NULL );
    if (len > 1) WriteFile( out, bytes, len - 1, &written, NULL );
}

#define print_error(...) print( GetStdHandle( STD_ERROR_HANDLE ), __VA_ARGS__ )
#define print_line(...)  print( GetStdHandle( STD_OUTPUT_HANDLE ), __VA_ARGS__ )

static int usage( void )
{
    print_line( L"Expands compressed files and takes files out of cabinets.\r\n\r\n"
                L"EXPAND [-R] Source Destination\r\n"
                L"EXPAND -R Source [Destination]\r\n"
                L"EXPAND -D Source.cab [-F:Files]\r\n"
                L"EXPAND Source.cab -F:Files Destination\r\n\r\n"
                L"  -R           Gives the expanded file its original name.\r\n"
                L"  -D           Lists the files in a cabinet.\r\n"
                L"  -F:Files     Which files to take out of a cabinet, such as -F:* or -F:*.dll.\r\n"
                L"  Destination  A file or a folder. For several files it has to be a folder.\r\n" );
    return 1;
}

static BOOL is_dir( const WCHAR *path )
{
    DWORD attr = GetFileAttributesW( path );
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

/* The name of a file in a cabinet must not lead out of the destination */
static BOOL is_safe_name( const WCHAR *name )
{
    const WCHAR *p = name;

    if (!*name || wcschr( name, ':' )) return FALSE;
    while (*p)
    {
        size_t len = wcscspn( p, L"\\/" );
        if (!len || (len == 1 && p[0] == '.') || (len == 2 && p[0] == '.' && p[1] == '.')) return FALSE;
        p += len;
        if (*p && !*++p) return FALSE;
    }
    return TRUE;
}

static const WCHAR *file_part( const WCHAR *name )
{
    const WCHAR *p, *ret = name;
    for (p = name; *p; p++) if (*p == '\\' || *p == '/') ret = p + 1;
    return ret;
}

static UINT CALLBACK cabinet_callback( PVOID context, UINT notification, UINT_PTR param1, UINT_PTR param2 )
{
    struct job *job = context;
    FILE_IN_CABINET_INFO_W *info = (FILE_IN_CABINET_INFO_W *)param1;
    const WCHAR *name;
    WCHAR *p;

    switch (notification)
    {
    case SPFILENOTIFY_FILEINCABINET:
        name = info->NameInCabinet;
        while (*name == '\\' || *name == '/') name++;
        if (job->pattern && !PathMatchSpecW( file_part( name ), job->pattern )) return FILEOP_SKIP;
        job->files++;
        if (job->list)
        {
            print_line( L"%s: %s\r\n", file_part( job->source ), name );
            return FILEOP_SKIP;
        }
        if (job->count) return FILEOP_SKIP;

        if (!job->target_is_dir)
        {
            lstrcpynW( info->FullTargetName, job->target, ARRAYSIZE(info->FullTargetName) );
            return FILEOP_DOIT;
        }
        if (!is_safe_name( name ) ||
            lstrlenW( job->target ) + 1 + lstrlenW( name ) >= ARRAYSIZE(info->FullTargetName))
        {
            print_error( L"%s: can't write %s\r\n", program, name );
            job->failed = TRUE;
            return FILEOP_SKIP;
        }
        wcscpy( info->FullTargetName, job->target );
        wcscat( info->FullTargetName, L"\\" );
        p = info->FullTargetName + lstrlenW( info->FullTargetName );
        wcscpy( p, name );
        for (; *p; p++)
        {
            if (*p != '\\' && *p != '/') continue;
            *p = 0;
            CreateDirectoryW( info->FullTargetName, NULL );
            *p = '\\';
        }
        return FILEOP_DOIT;

    case SPFILENOTIFY_FILEEXTRACTED:
    {
        const FILEPATHS_W *paths = (const FILEPATHS_W *)param1;
        if (paths->Win32Error != NO_ERROR)
        {
            print_error( L"%s: can't write %s (error %u)\r\n", program, paths->Target, paths->Win32Error );
            job->failed = TRUE;
        }
        return NO_ERROR;
    }

    case SPFILENOTIFY_NEEDNEWCABINET:
        return ERROR_FILE_NOT_FOUND;
    }
    return NO_ERROR;
}

static int expand_cabinet( struct job *job, BOOL rename )
{
    if (job->list)
    {
        if (!SetupIterateCabinetW( job->source, 0, cabinet_callback, job )) goto failed;
        print_line( L"%u files total.\r\n", job->files );
        return 0;
    }

    job->count = TRUE;
    if (!SetupIterateCabinetW( job->source, 0, cabinet_callback, job )) goto failed;
    job->count = FALSE;
    if (!job->files)
    {
        print_error( L"%s: no such file in %s\r\n", program, job->source );
        return 1;
    }
    if (!job->target_is_dir && (rename || job->files > 1))
    {
        print_error( L"%s: %s is no folder\r\n", program, job->target );
        return 1;
    }

    if (!SetupIterateCabinetW( job->source, 0, cabinet_callback, job )) goto failed;
    return job->failed ? 1 : 0;

failed:
    print_error( L"%s: can't read the cabinet %s (error %u)\r\n", program, job->source, GetLastError() );
    return 1;
}

static int expand_lz( const WCHAR *source, const WCHAR *target )
{
    WCHAR in[MAX_PATH], out[MAX_PATH];
    OFSTRUCT ofin, ofout;
    INT hin, hout;
    LONG error;

    lstrcpynW( in, source, MAX_PATH );
    lstrcpynW( out, target, MAX_PATH );
    if ((hin = LZOpenFileW( in, &ofin, OF_READ )) < 0)
    {
        print_error( L"%s: can't open input file %s\r\n", program, source );
        return 1;
    }
    if ((hout = LZOpenFileW( out, &ofout, OF_CREATE | OF_WRITE )) < 0)
    {
        LZClose( hin );
        print_error( L"%s: can't open output file %s\r\n", program, target );
        return 1;
    }
    error = LZCopy( hin, hout );
    LZClose( hin );
    LZClose( hout );
    if (error < 0)
    {
        print_error( L"%s: LZCopy failed, error is %d\r\n", program, error );
        return 1;
    }
    return 0;
}

int wmain( int argc, WCHAR *argv[] )
{
    WCHAR source[MAX_PATH], target[MAX_PATH], name[MAX_PATH], actual[MAX_PATH], *p;
    const WCHAR *source_arg = NULL, *target_arg = NULL, *pattern = NULL;
    BOOL rename = FALSE, list = FALSE, slash;
    struct job job = { 0 };
    UINT comp;
    int i;

    /* Options may stand anywhere, setup programs often put -F: last */
    for (i = 1; i < argc; i++)
    {
        WCHAR *arg = argv[i];

        if ((arg[0] == '-' || arg[0] == '/') && arg[1])
        {
            WCHAR option = towupper( arg[1] );

            if (option == 'F' && arg[2] == ':' && arg[3]) pattern = arg + 3;
            else if ((option == 'R' || option == 'I') && !arg[2]) rename = TRUE;
            else if (option == 'D' && !arg[2]) list = TRUE;
            else return usage();
        }
        else if (!source_arg) source_arg = arg;
        else if (!target_arg) target_arg = arg;
        else return usage();
    }
    if (!source_arg || (!target_arg && !rename && !list)) return usage();

    if (!GetFullPathNameW( source_arg, MAX_PATH, source, NULL ) ||
        !SetupGetFileCompressionInfoExW( source, actual, MAX_PATH, NULL, NULL, NULL, &comp ))
    {
        print_error( L"%s: can't open input file %s\r\n", program, source_arg );
        return 1;
    }

    if (target_arg)
    {
        if (!GetFullPathNameW( target_arg, MAX_PATH, target, NULL )) return usage();
    }
    else
    {
        /* Next to the compressed file */
        wcscpy( target, source );
        *(WCHAR *)file_part( target ) = 0;
    }
    slash = FALSE;
    if ((p = wcschr( target, 0 )) > target && p[-1] == '\\')
    {
        slash = TRUE;
        p[-1] = 0;
    }

    job.source = source;
    job.pattern = pattern;
    job.target = target;
    job.target_is_dir = slash || is_dir( target );
    job.list = list;

    if (comp == FILE_COMPRESSION_MSZIP)
        return expand_cabinet( &job, rename );

    if (list || (pattern && wcscmp( pattern, L"*" ) && wcscmp( pattern, L"*.*" )))
    {
        print_error( L"%s: %s is no cabinet\r\n", program, source );
        return 1;
    }

    /* One compressed file */
    if (job.target_is_dir || rename)
    {
        wcscpy( name, source );
        if (rename && comp == FILE_COMPRESSION_WINLZA) GetExpandedNameW( source, name );
        if (!job.target_is_dir)
        {
            print_error( L"%s: %s is no folder\r\n", program, target );
            return 1;
        }
        if (lstrlenW( target ) + 1 + lstrlenW( file_part( name ) ) >= MAX_PATH) return usage();
        wcscat( target, L"\\" );
        wcscat( target, file_part( name ) );
    }
    if (!lstrcmpiW( source, target ))
    {
        print_error( L"%s: can't expand file to itself\r\n", program );
        return 1;
    }

    if (comp == FILE_COMPRESSION_WINLZA)
        return expand_lz( source, target );

    if (!CopyFileW( source, target, FALSE ))
    {
        print_error( L"%s: can't copy %s (error %u)\r\n", program, source, GetLastError() );
        return 1;
    }
    return 0;
}
