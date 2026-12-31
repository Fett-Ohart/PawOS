/*
 * Speech API (SAPI) stream implementation.
 *
 * Copyright 2020 Gijs Vermeulen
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

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"

#include "sapiddk.h"
#include "sperror.h"
#include "mmreg.h"
#include "shlwapi.h"

#include "wine/debug.h"

#include "sapi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(sapi);

struct spstream
{
    ISpStream ISpStream_iface;
    LONG ref;

    IStream *base_stream;
    GUID format;
    WAVEFORMATEX *wfx;
    BOOL closed;

    /* PawOS: sound files */
    BOOL writing;
    ULONG data_start;
};

static inline struct spstream *impl_from_ISpStream(ISpStream *iface)
{
    return CONTAINING_RECORD(iface, struct spstream, ISpStream_iface);
}

static HRESULT WINAPI spstream_QueryInterface(ISpStream *iface, REFIID iid, void **obj)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %s, %p).\n", iface, debugstr_guid(iid), obj);

    if (IsEqualIID(iid, &IID_IUnknown) ||
        IsEqualIID(iid, &IID_ISequentialStream) ||
        IsEqualIID(iid, &IID_IStream) ||
        IsEqualIID(iid, &IID_ISpStreamFormat) ||
        IsEqualIID(iid, &IID_ISpStream))
        *obj = &This->ISpStream_iface;
    else
    {
        *obj = NULL;
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*obj);
    return S_OK;
}

static ULONG WINAPI spstream_AddRef(ISpStream *iface)
{
    struct spstream *This = impl_from_ISpStream(iface);
    ULONG ref = InterlockedIncrement(&This->ref);

    TRACE("(%p): ref=%lu.\n", iface, ref);

    return ref;
}

/* PawOS: the file starts with the sizes, which are only known at the end */
static void finish_wave_file(struct spstream *This)
{
    static const LARGE_INTEGER zero;
    LARGE_INTEGER pos;
    ULARGE_INTEGER end;
    DWORD size;

    if (!This->writing) return;
    This->writing = FALSE;

    if (FAILED(IStream_Seek(This->base_stream, zero, STREAM_SEEK_END, &end)) || end.QuadPart < This->data_start)
        return;
    if ((end.QuadPart - This->data_start) & 1)
    {
        BYTE pad = 0;
        IStream_Write(This->base_stream, &pad, 1, NULL);
    }

    size = (DWORD)(end.QuadPart - This->data_start);
    pos.QuadPart = This->data_start - sizeof(size);
    if (SUCCEEDED(IStream_Seek(This->base_stream, pos, STREAM_SEEK_SET, NULL)))
        IStream_Write(This->base_stream, &size, sizeof(size), NULL);

    size = (DWORD)(end.QuadPart - 8 + (size & 1));
    pos.QuadPart = 4;
    if (SUCCEEDED(IStream_Seek(This->base_stream, pos, STREAM_SEEK_SET, NULL)))
        IStream_Write(This->base_stream, &size, sizeof(size), NULL);
}

static HRESULT write_wave_header(IStream *stream, const WAVEFORMATEX *wfx, ULONG *data_start)
{
    DWORD fmt_size = wfx->wFormatTag == WAVE_FORMAT_PCM ? sizeof(PCMWAVEFORMAT) : sizeof(*wfx) + wfx->cbSize;
    DWORD head[5] = { MAKEFOURCC('R','I','F','F'), 0, MAKEFOURCC('W','A','V','E'), MAKEFOURCC('f','m','t',' '), fmt_size };
    DWORD data[2] = { MAKEFOURCC('d','a','t','a'), 0 };
    BYTE pad = 0;
    HRESULT hr;

    if (FAILED(hr = IStream_Write(stream, head, sizeof(head), NULL))) return hr;
    if (FAILED(hr = IStream_Write(stream, wfx, fmt_size, NULL))) return hr;
    if ((fmt_size & 1) && FAILED(hr = IStream_Write(stream, &pad, 1, NULL))) return hr;
    *data_start = sizeof(head) + fmt_size + (fmt_size & 1) + sizeof(data);
    return IStream_Write(stream, data, sizeof(data), NULL);
}

static HRESULT read_wave_header(IStream *stream, WAVEFORMATEX **wfx, ULONG *data_start)
{
    DWORD head[3], chunk[2];
    ULONG read, pos = sizeof(head);
    LARGE_INTEGER next;
    HRESULT hr;

    *wfx = NULL;
    if (FAILED(hr = IStream_Read(stream, head, sizeof(head), &read))) return hr;
    if (read != sizeof(head) || head[0] != MAKEFOURCC('R','I','F','F') || head[2] != MAKEFOURCC('W','A','V','E'))
        return SPERR_UNSUPPORTED_FORMAT;

    for (;;)
    {
        if (FAILED(hr = IStream_Read(stream, chunk, sizeof(chunk), &read))) return hr;
        if (read != sizeof(chunk)) return SPERR_UNSUPPORTED_FORMAT;
        pos += sizeof(chunk);

        if (chunk[0] == MAKEFOURCC('d','a','t','a') && *wfx)
        {
            *data_start = pos;
            return S_OK;
        }
        if (chunk[0] == MAKEFOURCC('f','m','t',' ') && !*wfx)
        {
            if (chunk[1] < sizeof(PCMWAVEFORMAT) || chunk[1] > 0x1000) return SPERR_UNSUPPORTED_FORMAT;
            if (!(*wfx = calloc(1, max(chunk[1], sizeof(WAVEFORMATEX))))) return E_OUTOFMEMORY;
            if (FAILED(hr = IStream_Read(stream, *wfx, chunk[1], &read))) return hr;
            if (read != chunk[1]) return SPERR_UNSUPPORTED_FORMAT;
            if (chunk[1] <= sizeof(WAVEFORMATEX)) (*wfx)->cbSize = 0;
            else (*wfx)->cbSize = min((*wfx)->cbSize, chunk[1] - sizeof(WAVEFORMATEX));
        }
        if (chunk[1] > 0x7fffffff - pos) return SPERR_UNSUPPORTED_FORMAT;
        pos += chunk[1] + (chunk[1] & 1);
        next.QuadPart = pos;
        if (FAILED(hr = IStream_Seek(stream, next, STREAM_SEEK_SET, NULL))) return hr;
    }
}

static ULONG WINAPI spstream_Release(ISpStream *iface)
{
    struct spstream *This = impl_from_ISpStream(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    TRACE("(%p): ref=%lu.\n", iface, ref);

    if (!ref)
    {
        if (This->base_stream)
        {
            finish_wave_file(This);
            IStream_Release(This->base_stream);
        }
        free(This->wfx);
        free(This);
    }

    return ref;
}

static HRESULT WINAPI spstream_Read(ISpStream *iface, void *pv, ULONG cb, ULONG *read)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %p, %ld, %p).\n", iface, pv, cb, read);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_Read(This->base_stream, pv, cb, read);
}

static HRESULT WINAPI spstream_Write(ISpStream *iface, const void *pv, ULONG cb, ULONG *written)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %p, %ld, %p).\n", iface, pv, cb, written);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_Write(This->base_stream, pv, cb, written);
}

static HRESULT WINAPI spstream_Seek(ISpStream *iface, LARGE_INTEGER mode, DWORD origin, ULARGE_INTEGER *position)
{
    struct spstream *This = impl_from_ISpStream(iface);
    HRESULT hr;

    TRACE("(%p, %s, %ld, %p).\n", iface, wine_dbgstr_longlong(mode.QuadPart), origin, position);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    if (origin == STREAM_SEEK_SET)
        mode.QuadPart += This->data_start;
    if (SUCCEEDED(hr = IStream_Seek(This->base_stream, mode, origin, position)) && position)
        position->QuadPart -= min(position->QuadPart, This->data_start);
    return hr;
}

static HRESULT WINAPI spstream_SetSize(ISpStream *iface, ULARGE_INTEGER size)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %s).\n", iface, wine_dbgstr_longlong(size.QuadPart));

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_SetSize(This->base_stream, size);
}

static HRESULT WINAPI spstream_CopyTo(ISpStream *iface, IStream *stream, ULARGE_INTEGER cb,
                                      ULARGE_INTEGER *read, ULARGE_INTEGER *written)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %p, %s, %p, %p).\n", iface, stream, wine_dbgstr_longlong(cb.QuadPart), read, written);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_CopyTo(This->base_stream, stream, cb, read, written);
}

static HRESULT WINAPI spstream_Commit(ISpStream *iface, DWORD flag)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %ld).\n", iface, flag);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_Commit(This->base_stream, flag);
}

static HRESULT WINAPI spstream_Revert(ISpStream *iface)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p).\n", iface);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_Revert(This->base_stream);
}

static HRESULT WINAPI spstream_LockRegion(ISpStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER cb, DWORD type)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %s, %s, %ld).\n", iface, wine_dbgstr_longlong(offset.QuadPart),
          wine_dbgstr_longlong(cb.QuadPart), type);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_LockRegion(This->base_stream, offset, cb, type);
}

static HRESULT WINAPI spstream_UnlockRegion(ISpStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER cb, DWORD type)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %s, %s, %ld).\n", iface, wine_dbgstr_longlong(offset.QuadPart),
          wine_dbgstr_longlong(cb.QuadPart), type);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_UnlockRegion(This->base_stream, offset, cb, type);
}

static HRESULT WINAPI spstream_Stat(ISpStream *iface, STATSTG *statstg, DWORD flag)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %p, %ld).\n", iface, statstg, flag);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    return IStream_Stat(This->base_stream, statstg, flag);
}

static HRESULT WINAPI spstream_Clone(ISpStream *iface, IStream **stream)
{
    TRACE("(%p, %p).\n", iface, stream);

    return E_NOTIMPL;
}

static HRESULT WINAPI spstream_GetFormat(ISpStream *iface, GUID *format, WAVEFORMATEX **wfx)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %p, %p).\n", iface, format, wfx);

    if (!format)
        return E_POINTER;

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    if (This->wfx)
    {
        if (!wfx)
            return E_POINTER;
        if (!(*wfx = CoTaskMemAlloc(sizeof(WAVEFORMATEX) + This->wfx->cbSize)))
            return E_OUTOFMEMORY;
        memcpy(*wfx, This->wfx, sizeof(WAVEFORMATEX) + This->wfx->cbSize);
    }

    *format = This->format;

    return S_OK;
}

static HRESULT WINAPI spstream_SetBaseStream(ISpStream *iface, IStream *stream, REFGUID format,
                                             const WAVEFORMATEX *wfx)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %p, %s, %p).\n", iface, stream, debugstr_guid(format), wfx);

    if (!stream || !format)
        return E_INVALIDARG;

    if (This->base_stream || This->closed)
        return SPERR_ALREADY_INITIALIZED;

    This->format = *format;
    if (IsEqualGUID(format, &SPDFID_WaveFormatEx))
    {
        if (!wfx)
            return E_INVALIDARG;
        if (!(This->wfx = malloc(sizeof(WAVEFORMATEX) + wfx->cbSize)))
            return E_OUTOFMEMORY;
        memcpy(This->wfx, wfx, sizeof(WAVEFORMATEX) + wfx->cbSize);
    }

    IStream_AddRef(stream);
    This->base_stream = stream;
    return S_OK;
}

static HRESULT WINAPI spstream_GetBaseStream(ISpStream *iface, IStream **stream)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p, %p).\n", iface, stream);

    if (!stream)
        return E_INVALIDARG;

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    *stream = This->base_stream;
    if (*stream)
        IStream_AddRef(*stream);
    return S_OK;
}

static HRESULT WINAPI spstream_BindToFile(ISpStream *iface, LPCWSTR filename, SPFILEMODE mode,
                                          const GUID *format, const WAVEFORMATEX* wave,
                                          ULONGLONG interest)
{
    static const WAVEFORMATEX default_format = { WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0 };
    struct spstream *This = impl_from_ISpStream(iface);
    WAVEFORMATEX *file_format = NULL;
    IStream *stream;
    HRESULT hr;

    TRACE("(%p, %s, %d, %s, %p, %s).\n", iface, debugstr_w(filename), mode, debugstr_guid(format),
          wave, wine_dbgstr_longlong(interest));

    if (!filename || (unsigned int)mode >= SPFM_NUM_MODES)
        return E_INVALIDARG;
    if (This->base_stream || This->closed)
        return SPERR_ALREADY_INITIALIZED;

    if (mode == SPFM_CREATE || mode == SPFM_CREATE_ALWAYS)
    {
        if (format && !IsEqualGUID(format, &GUID_NULL) && !IsEqualGUID(format, &SPDFID_WaveFormatEx))
            return SPERR_UNSUPPORTED_FORMAT;
        if (!wave) wave = &default_format;

        if (FAILED(hr = SHCreateStreamOnFileEx(filename, STGM_READWRITE | STGM_SHARE_DENY_WRITE |
                                               (mode == SPFM_CREATE_ALWAYS ? STGM_CREATE : STGM_FAILIFTHERE),
                                               FILE_ATTRIBUTE_NORMAL, TRUE, NULL, &stream)))
            return hr;
        if (SUCCEEDED(hr = write_wave_header(stream, wave, &This->data_start)))
        {
            hr = spstream_SetBaseStream(iface, stream, &SPDFID_WaveFormatEx, wave);
            This->writing = SUCCEEDED(hr);
        }
    }
    else
    {
        if (FAILED(hr = SHCreateStreamOnFileEx(filename, (mode == SPFM_OPEN_READONLY ? STGM_READ : STGM_READWRITE) |
                                               STGM_SHARE_DENY_WRITE, 0, FALSE, NULL, &stream)))
            return hr;
        if (SUCCEEDED(hr = read_wave_header(stream, &file_format, &This->data_start)))
            hr = spstream_SetBaseStream(iface, stream, &SPDFID_WaveFormatEx, file_format);
        free(file_format);
    }

    if (FAILED(hr)) This->data_start = 0;
    IStream_Release(stream);
    return hr;
}

static HRESULT WINAPI spstream_Close(ISpStream *iface)
{
    struct spstream *This = impl_from_ISpStream(iface);

    TRACE("(%p).\n", iface);

    if (This->closed)
        return SPERR_STREAM_CLOSED;
    else if (!This->base_stream)
        return SPERR_UNINITIALIZED;

    finish_wave_file(This);
    IStream_Release(This->base_stream);
    This->base_stream = NULL;
    This->closed = TRUE;
    return S_OK;
}

static const ISpStreamVtbl spstream_vtbl =
{
    spstream_QueryInterface,
    spstream_AddRef,
    spstream_Release,
    spstream_Read,
    spstream_Write,
    spstream_Seek,
    spstream_SetSize,
    spstream_CopyTo,
    spstream_Commit,
    spstream_Revert,
    spstream_LockRegion,
    spstream_UnlockRegion,
    spstream_Stat,
    spstream_Clone,
    spstream_GetFormat,
    spstream_SetBaseStream,
    spstream_GetBaseStream,
    spstream_BindToFile,
    spstream_Close
};

HRESULT speech_stream_create(IUnknown *outer, REFIID iid, void **obj)
{
    struct spstream *This = malloc(sizeof(*This));
    HRESULT hr;

    if (!This) return E_OUTOFMEMORY;
    This->ISpStream_iface.lpVtbl = &spstream_vtbl;
    This->ref = 1;

    This->base_stream = NULL;
    This->format = GUID_NULL;
    This->wfx = NULL;
    This->closed = FALSE;
    This->writing = FALSE;
    This->data_start = 0;

    hr = ISpStream_QueryInterface(&This->ISpStream_iface, iid, obj);

    ISpStream_Release(&This->ISpStream_iface);
    return hr;
}
