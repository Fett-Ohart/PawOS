/*
 * Speech API (SAPI) text-to-speech implementation.
 *
 * Copyright 2019 Jactry Zeng for CodeWeavers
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

#include <mmsystem.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>

#include "sapiddk.h"
#include "sperror.h"

#include "wine/debug.h"

#include "sapi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(sapi);

struct speech_voice
{
    ISpeechVoice ISpeechVoice_iface;
    ISpVoice ISpVoice_iface;
    IConnectionPointContainer IConnectionPointContainer_iface;
    LONG ref;

    ISpStreamFormat *output;
    BOOL allow_format_changes;
    ISpObjectToken *engine_token;
    ISpTTSEngine *engine;
    LONG cur_stream_num;
    DWORD actions;
    USHORT volume;
    LONG rate;
    SPVSTATE state;
    struct async_queue queue;
    ULONG last_stream_num;
    HRESULT last_hr;
    SPVPRIORITY priority;
    BOOL paused;

    /* What the program wants to hear about, and how (PawOS) */
    ULONGLONG interest, queued;
    ISpNotifySink *notify_sink;
    SPNOTIFYCALLBACK *notify_function;
    HWND notify_hwnd;
    UINT notify_msg;
    WPARAM notify_wparam;
    LPARAM notify_lparam;
    HANDLE notify_event;
    SPEVENT events[64];
    ULONG event_count;

    CRITICAL_SECTION cs;
};

/* A simple converter in place of the Media Foundation one that Wine uses (PawOS) */
struct resampler
{
    WAVEFORMATEXTENSIBLE in, out;
    BOOL out_float;
    double pos;         /* of the next sample to write, counted from 'last' */
    short last[2];
};

static inline struct speech_voice *impl_from_ISpeechVoice(ISpeechVoice *iface)
{
    return CONTAINING_RECORD(iface, struct speech_voice, ISpeechVoice_iface);
}

static inline struct speech_voice *impl_from_ISpVoice(ISpVoice *iface)
{
    return CONTAINING_RECORD(iface, struct speech_voice, ISpVoice_iface);
}

static inline struct speech_voice *impl_from_IConnectionPointContainer(IConnectionPointContainer *iface)
{
    return CONTAINING_RECORD(iface, struct speech_voice, IConnectionPointContainer_iface);
}

struct tts_engine_site
{
    ISpTTSEngineSite ISpTTSEngineSite_iface;
    LONG ref;

    struct speech_voice *voice;
    ULONG stream_num;
    BOOL use_resampler;
    struct resampler resampler;
};

static inline struct tts_engine_site *impl_from_ISpTTSEngineSite(ISpTTSEngineSite *iface)
{
    return CONTAINING_RECORD(iface, struct tts_engine_site, ISpTTSEngineSite_iface);
}

static const char *debugstr_wfx(const WAVEFORMATEX *wfx)
{
    if (!wfx) return "(null)";
    if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
    {
        const WAVEFORMATEXTENSIBLE *wfxe = (const WAVEFORMATEXTENSIBLE *)wfx;

        return wine_dbg_sprintf(
                "tag: %#x (%s), ch: %u (mask: %#lx), rate: %lu, avgbps: %lu, align: %u, depth: %u",
                wfx->wFormatTag, debugstr_guid(&wfxe->SubFormat), wfx->nChannels, wfxe->dwChannelMask,
                wfx->nSamplesPerSec, wfx->nAvgBytesPerSec, wfx->nBlockAlign, wfx->wBitsPerSample);
    }
    return wine_dbg_sprintf("tag: %#x, ch: %u, rate: %lu, avgbps: %lu, align: %u, depth: %u",
                            wfx->wFormatTag, wfx->nChannels, wfx->nSamplesPerSec,
                            wfx->nAvgBytesPerSec, wfx->nBlockAlign, wfx->wBitsPerSample);
}

static HRESULT create_token_category(const WCHAR *cat_id, ISpObjectTokenCategory **cat)
{
    HRESULT hr;
    if (FAILED(hr = CoCreateInstance(&CLSID_SpObjectTokenCategory, NULL, CLSCTX_INPROC_SERVER,
                                     &IID_ISpObjectTokenCategory, (void **)cat)))
        return hr;
    return ISpObjectTokenCategory_SetId(*cat, cat_id, FALSE);
}

static HRESULT create_default_token(const WCHAR *cat_id, ISpObjectToken **token)
{
    ISpObjectTokenCategory *cat;
    WCHAR *default_token_id = NULL;
    HRESULT hr;

    TRACE("(%s, %p).\n", debugstr_w(cat_id), token);

    if (FAILED(hr = create_token_category(cat_id, &cat)))
        return hr;

    hr = ISpObjectTokenCategory_GetDefaultTokenId(cat, &default_token_id);
    ISpObjectTokenCategory_Release(cat);
    if (FAILED(hr))
        return hr;

    if (FAILED(hr = CoCreateInstance(&CLSID_SpObjectToken, NULL, CLSCTX_INPROC_SERVER,
                                     &IID_ISpObjectToken, (void **)token)))
        goto done;

    if (FAILED(hr = ISpObjectToken_SetId(*token, NULL, default_token_id, FALSE)))
    {
        ISpObjectToken_Release(*token);
        *token = NULL;
    }

done:
    CoTaskMemFree(default_token_id);
    return hr;
}

/* ISpeechVoice interface */
static HRESULT WINAPI speech_voice_QueryInterface(ISpeechVoice *iface, REFIID iid, void **obj)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %s %p).\n", iface, debugstr_guid(iid), obj);

    if (IsEqualIID(iid, &IID_IUnknown) ||
        IsEqualIID(iid, &IID_IDispatch) ||
        IsEqualIID(iid, &IID_ISpeechVoice))
        *obj = &This->ISpeechVoice_iface;
    else if (IsEqualIID(iid, &IID_ISpVoice))
        *obj = &This->ISpVoice_iface;
    else if (IsEqualIID(iid, &IID_IConnectionPointContainer))
        *obj = &This->IConnectionPointContainer_iface;
    else
    {
        *obj = NULL;
        FIXME("interface %s not implemented.\n", debugstr_guid(iid));
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*obj);
    return S_OK;
}

static ULONG WINAPI speech_voice_AddRef(ISpeechVoice *iface)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);
    ULONG ref = InterlockedIncrement(&This->ref);

    TRACE("(%p): ref=%lu.\n", iface, ref);

    return ref;
}

static ULONG WINAPI speech_voice_Release(ISpeechVoice *iface)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    TRACE("(%p): ref=%lu.\n", iface, ref);

    if (!ref)
    {
        async_cancel_queue(&This->queue);
        if (This->output) ISpStreamFormat_Release(This->output);
        if (This->notify_sink) ISpNotifySink_Release(This->notify_sink);
        if (This->notify_event) CloseHandle(This->notify_event);
        if (This->engine_token) ISpObjectToken_Release(This->engine_token);
        if (This->engine) ISpTTSEngine_Release(This->engine);
        DeleteCriticalSection(&This->cs);

        free(This);
    }

    return ref;
}

static HRESULT WINAPI speech_voice_GetTypeInfoCount(ISpeechVoice *iface, UINT *count)
{
    TRACE("(%p, %p).\n", iface, count);
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI speech_voice_GetTypeInfo(ISpeechVoice *iface, UINT index, LCID lcid,
                                               ITypeInfo **type_info)
{
    TRACE("(%p, %u, %#lx, %p).\n", iface, index, lcid, type_info);
    if (index != 0) return DISP_E_BADINDEX;
    return get_typeinfo(ISpeechVoice_tid, type_info);
}

static HRESULT WINAPI speech_voice_GetIDsOfNames(ISpeechVoice *iface, REFIID riid, LPOLESTR *names,
                                                 UINT count, LCID lcid, DISPID *dispids)
{
    ITypeInfo *typeinfo;
    HRESULT hr;

    TRACE("(%p, %s, %p, %u, %#lx, %p).\n", iface, debugstr_guid(riid), names, count, lcid, dispids);

    if (FAILED(hr = get_typeinfo(ISpeechVoice_tid, &typeinfo)))
        return hr;
    hr = ITypeInfo_GetIDsOfNames(typeinfo, names, count, dispids);
    ITypeInfo_Release(typeinfo);
    return hr;
}

static HRESULT WINAPI speech_voice_Invoke(ISpeechVoice *iface, DISPID dispid, REFIID riid, LCID lcid,
                                          WORD flags, DISPPARAMS *params, VARIANT *result,
                                          EXCEPINFO *excepinfo, UINT *argerr)
{
    ITypeInfo *typeinfo;
    HRESULT hr;

    TRACE("(%p, %ld, %s, %#lx, %#x, %p, %p, %p, %p).\n", iface, dispid, debugstr_guid(riid),
          lcid, flags, params, result, excepinfo, argerr);

    if (FAILED(hr = get_typeinfo(ISpeechVoice_tid, &typeinfo)))
        return hr;
    hr = ITypeInfo_Invoke(typeinfo, iface, dispid, flags, params, result, excepinfo, argerr);
    ITypeInfo_Release(typeinfo);
    return hr;
}

static HRESULT WINAPI speech_voice_get_Status(ISpeechVoice *iface, ISpeechVoiceStatus **status)
{
    FIXME("(%p, %p): stub.\n", iface, status);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_get_Voice(ISpeechVoice *iface, ISpeechObjectToken **voice)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);
    ISpObjectToken *token;
    HRESULT hr;

    TRACE("(%p, %p).\n", iface, voice);

    if (!voice) return E_POINTER;
    if (FAILED(hr = ISpVoice_GetVoice(&This->ISpVoice_iface, &token)))
        return hr;
    hr = ISpObjectToken_QueryInterface(token, &IID_ISpeechObjectToken, (void **)voice);
    ISpObjectToken_Release(token);
    return hr;
}

static HRESULT WINAPI speech_voice_putref_Voice(ISpeechVoice *iface, ISpeechObjectToken *voice)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);
    ISpObjectToken *token;
    HRESULT hr;

    TRACE("(%p, %p).\n", iface, voice);

    if (!voice) return E_INVALIDARG;
    if (FAILED(hr = ISpeechObjectToken_QueryInterface(voice, &IID_ISpObjectToken, (void **)&token)))
        return hr;
    hr = ISpVoice_SetVoice(&This->ISpVoice_iface, token);
    ISpObjectToken_Release(token);
    return hr;
}

static HRESULT WINAPI speech_voice_get_AudioOutput(ISpeechVoice *iface, ISpeechObjectToken **output)
{
    FIXME("(%p, %p): stub.\n", iface, output);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_putref_AudioOutput(ISpeechVoice *iface, ISpeechObjectToken *output)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %p).\n", iface, output);

    return ISpVoice_SetOutput(&This->ISpVoice_iface, (IUnknown *)output, This->allow_format_changes);
}

static HRESULT WINAPI speech_voice_get_AudioOutputStream(ISpeechVoice *iface, ISpeechBaseStream **output)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);
    ISpStreamFormat *stream;
    HRESULT hr;

    TRACE("(%p, %p).\n", iface, output);

    if (!output) return E_POINTER;
    *output = NULL;
    if ((hr = ISpVoice_GetOutputStream(&This->ISpVoice_iface, &stream)) != S_OK)
        return hr;
    hr = ISpStreamFormat_QueryInterface(stream, &IID_ISpeechBaseStream, (void **)output);
    ISpStreamFormat_Release(stream);
    return hr;
}

static HRESULT WINAPI speech_voice_putref_AudioOutputStream(ISpeechVoice *iface, ISpeechBaseStream *output)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %p).\n", iface, output);

    return ISpVoice_SetOutput(&This->ISpVoice_iface, (IUnknown *)output, This->allow_format_changes);
}

static HRESULT WINAPI speech_voice_get_Rate(ISpeechVoice *iface, LONG *rate)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %p).\n", iface, rate);

    if (!rate) return E_POINTER;
    return ISpVoice_GetRate(&This->ISpVoice_iface, rate);
}

static HRESULT WINAPI speech_voice_put_Rate(ISpeechVoice *iface, LONG rate)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %ld).\n", iface, rate);

    return ISpVoice_SetRate(&This->ISpVoice_iface, rate);
}

static HRESULT WINAPI speech_voice_get_Volume(ISpeechVoice *iface, LONG *volume)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);
    USHORT res = 0;
    HRESULT hr;

    TRACE("(%p, %p).\n", iface, volume);

    if (!volume) return E_POINTER;
    hr = ISpVoice_GetVolume(&This->ISpVoice_iface, &res);
    *volume = res;
    return hr;
}

static HRESULT WINAPI speech_voice_put_Volume(ISpeechVoice *iface, LONG volume)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %ld).\n", iface, volume);

    return ISpVoice_SetVolume(&This->ISpVoice_iface, (USHORT)volume);
}

static HRESULT WINAPI speech_voice_put_AllowAudioOutputFormatChangesOnNextSet(ISpeechVoice *iface,
                                                                              VARIANT_BOOL allow)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %d).\n", iface, allow);

    This->allow_format_changes = !!allow;
    return S_OK;
}

static HRESULT WINAPI speech_voice_get_AllowAudioOutputFormatChangesOnNextSet(ISpeechVoice *iface, VARIANT_BOOL *allow)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %p).\n", iface, allow);

    if (!allow) return E_POINTER;
    *allow = This->allow_format_changes ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

static HRESULT WINAPI speech_voice_get_EventInterests(ISpeechVoice *iface, SpeechVoiceEvents *flags)
{
    FIXME("(%p, %p): stub.\n", iface, flags);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_put_EventInterests(ISpeechVoice *iface, SpeechVoiceEvents flags)
{
    FIXME("(%p, %#x): stub.\n", iface, flags);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_put_Priority(ISpeechVoice *iface, SpeechVoicePriority priority)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %d).\n", iface, priority);

    return ISpVoice_SetPriority(&This->ISpVoice_iface, (SPVPRIORITY)priority);
}

static HRESULT WINAPI speech_voice_get_Priority(ISpeechVoice *iface, SpeechVoicePriority *priority)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);
    SPVPRIORITY value;

    TRACE("(%p, %p).\n", iface, priority);

    if (!priority) return E_POINTER;
    ISpVoice_GetPriority(&This->ISpVoice_iface, &value);
    *priority = (SpeechVoicePriority)value;
    return S_OK;
}

static HRESULT WINAPI speech_voice_put_AlertBoundary(ISpeechVoice *iface, SpeechVoiceEvents boundary)
{
    FIXME("(%p, %#x): stub.\n", iface, boundary);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_get_AlertBoundary(ISpeechVoice *iface, SpeechVoiceEvents *boundary)
{
    FIXME("(%p, %p): stub.\n", iface, boundary);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_put_SynchronousSpeakTimeout(ISpeechVoice *iface, LONG timeout)
{
    FIXME("(%p, %ld): stub.\n", iface, timeout);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_get_SynchronousSpeakTimeout(ISpeechVoice *iface, LONG *timeout)
{
    FIXME("(%p, %p): stub.\n", iface, timeout);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_Speak(ISpeechVoice *iface, BSTR text, SpeechVoiceSpeakFlags flags, LONG *number)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p, %s, %#x, %p).\n", iface, debugstr_w(text), flags, number);

    return ISpVoice_Speak(&This->ISpVoice_iface, text, flags, (ULONG *)number);
}

static HRESULT WINAPI speech_voice_SpeakStream(ISpeechVoice *iface, ISpeechBaseStream *stream,
                                               SpeechVoiceSpeakFlags flags, LONG *number)
{
    FIXME("(%p, %p, %#x, %p): stub.\n", iface, stream, flags, number);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_Pause(ISpeechVoice *iface)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p).\n", iface);

    return ISpVoice_Pause(&This->ISpVoice_iface);
}

static HRESULT WINAPI speech_voice_Resume(ISpeechVoice *iface)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);

    TRACE("(%p).\n", iface);

    return ISpVoice_Resume(&This->ISpVoice_iface);
}

static HRESULT WINAPI speech_voice_Skip(ISpeechVoice *iface, const BSTR type, LONG items, LONG *skipped)
{
    FIXME("(%p, %s, %ld, %p): stub.\n", iface, debugstr_w(type), items, skipped);

    return E_NOTIMPL;
}

static HRESULT get_tokens(const WCHAR *category, const WCHAR *required, const WCHAR *optional,
                          ISpeechObjectTokens **tokens)
{
    ISpObjectTokenCategory *cat;
    IEnumSpObjectTokens *token_enum;
    HRESULT hr;

    if (!tokens) return E_POINTER;

    if (FAILED(hr = create_token_category(category, &cat)))
        return hr;

    if (SUCCEEDED(hr = ISpObjectTokenCategory_EnumTokens(cat, required, optional, &token_enum)))
    {
        hr = IEnumSpObjectTokens_QueryInterface(token_enum, &IID_ISpeechObjectTokens, (void **)tokens);
        IEnumSpObjectTokens_Release(token_enum);
    }

    ISpObjectTokenCategory_Release(cat);
    return hr;
}

static HRESULT WINAPI speech_voice_GetVoices(ISpeechVoice *iface, BSTR required, BSTR optional,
                                             ISpeechObjectTokens **tokens)
{
    TRACE("(%p, %s, %s, %p).\n", iface, debugstr_w(required), debugstr_w(optional), tokens);

    return get_tokens(SPCAT_VOICES, required, optional, tokens);
}

static HRESULT WINAPI speech_voice_GetAudioOutputs(ISpeechVoice *iface, BSTR required, BSTR optional,
                                                   ISpeechObjectTokens **tokens)
{
    ISpObjectTokenEnumBuilder *builder;
    HRESULT hr;

    TRACE("(%p, %s, %s, %p).\n", iface, debugstr_w(required), debugstr_w(optional), tokens);

    if (SUCCEEDED(hr = get_tokens(SPCAT_AUDIOOUT, required, optional, tokens)) || !tokens)
        return hr;

    /* PawOS: nothing is listed here, everybody uses the default. An empty list, not an error */
    if (FAILED(hr = token_enum_create(NULL, &IID_ISpObjectTokenEnumBuilder, (void **)&builder)))
        return hr;
    if (SUCCEEDED(hr = ISpObjectTokenEnumBuilder_SetAttribs(builder, NULL, NULL)))
        hr = ISpObjectTokenEnumBuilder_QueryInterface(builder, &IID_ISpeechObjectTokens, (void **)tokens);
    ISpObjectTokenEnumBuilder_Release(builder);
    return hr;
}

static HRESULT WINAPI speech_voice_WaitUntilDone(ISpeechVoice *iface, LONG timeout, VARIANT_BOOL *done)
{
    struct speech_voice *This = impl_from_ISpeechVoice(iface);
    HRESULT hr;

    TRACE("(%p, %ld, %p).\n", iface, timeout, done);

    hr = ISpVoice_WaitUntilDone(&This->ISpVoice_iface, timeout);
    if (done) *done = hr == S_OK ? VARIANT_TRUE : VARIANT_FALSE;
    return SUCCEEDED(hr) ? S_OK : hr;
}

static HRESULT WINAPI speech_voice_SpeakCompleteEvent(ISpeechVoice *iface, LONG *handle)
{
    FIXME("(%p, %p): stub.\n", iface, handle);

    return E_NOTIMPL;
}

static HRESULT WINAPI speech_voice_IsUISupported(ISpeechVoice *iface, const BSTR typeui, const VARIANT *data,
                                                 VARIANT_BOOL *supported)
{
    TRACE("(%p, %s, %p, %p).\n", iface, debugstr_w(typeui), data, supported);

    if (!supported) return E_POINTER;
    *supported = VARIANT_FALSE;
    return S_OK;
}

static HRESULT WINAPI speech_voice_DisplayUI(ISpeechVoice *iface, LONG hwnd, BSTR title,
                                             const BSTR typeui, const VARIANT *data)
{
    FIXME("(%p, %ld, %s, %s, %p): stub.\n", iface, hwnd, debugstr_w(title), debugstr_w(typeui), data);

    return E_NOTIMPL;
}

static const ISpeechVoiceVtbl speech_voice_vtbl =
{
    speech_voice_QueryInterface,
    speech_voice_AddRef,
    speech_voice_Release,
    speech_voice_GetTypeInfoCount,
    speech_voice_GetTypeInfo,
    speech_voice_GetIDsOfNames,
    speech_voice_Invoke,
    speech_voice_get_Status,
    speech_voice_get_Voice,
    speech_voice_putref_Voice,
    speech_voice_get_AudioOutput,
    speech_voice_putref_AudioOutput,
    speech_voice_get_AudioOutputStream,
    speech_voice_putref_AudioOutputStream,
    speech_voice_get_Rate,
    speech_voice_put_Rate,
    speech_voice_get_Volume,
    speech_voice_put_Volume,
    speech_voice_put_AllowAudioOutputFormatChangesOnNextSet,
    speech_voice_get_AllowAudioOutputFormatChangesOnNextSet,
    speech_voice_get_EventInterests,
    speech_voice_put_EventInterests,
    speech_voice_put_Priority,
    speech_voice_get_Priority,
    speech_voice_put_AlertBoundary,
    speech_voice_get_AlertBoundary,
    speech_voice_put_SynchronousSpeakTimeout,
    speech_voice_get_SynchronousSpeakTimeout,
    speech_voice_Speak,
    speech_voice_SpeakStream,
    speech_voice_Pause,
    speech_voice_Resume,
    speech_voice_Skip,
    speech_voice_GetVoices,
    speech_voice_GetAudioOutputs,
    speech_voice_WaitUntilDone,
    speech_voice_SpeakCompleteEvent,
    speech_voice_IsUISupported,
    speech_voice_DisplayUI,
};

/* ISpVoice interface */
static HRESULT WINAPI spvoice_QueryInterface(ISpVoice *iface, REFIID iid, void **obj)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %s %p).\n", iface, debugstr_guid(iid), obj);

    return ISpeechVoice_QueryInterface(&This->ISpeechVoice_iface, iid, obj);
}

static ULONG WINAPI spvoice_AddRef(ISpVoice *iface)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    return ISpeechVoice_AddRef(&This->ISpeechVoice_iface);
}

static ULONG WINAPI spvoice_Release(ISpVoice *iface)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    return ISpeechVoice_Release(&This->ISpeechVoice_iface);
}

static void clear_notify(struct speech_voice *This)
{
    if (This->notify_sink) ISpNotifySink_Release(This->notify_sink);
    if (This->notify_event) CloseHandle(This->notify_event);
    This->notify_sink = NULL;
    This->notify_event = NULL;
    This->notify_function = NULL;
    This->notify_hwnd = NULL;
}

static HRESULT WINAPI spvoice_SetNotifySink(ISpVoice *iface, ISpNotifySink *sink)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    EnterCriticalSection(&This->cs);
    clear_notify(This);
    if ((This->notify_sink = sink)) ISpNotifySink_AddRef(sink);
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_SetNotifyWindowMessage(ISpVoice *iface, HWND hwnd, UINT msg,
                                                     WPARAM wparam, LPARAM lparam)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    EnterCriticalSection(&This->cs);
    clear_notify(This);
    This->notify_hwnd = hwnd;
    This->notify_msg = msg;
    This->notify_wparam = wparam;
    This->notify_lparam = lparam;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_SetNotifyCallbackFunction(ISpVoice *iface, SPNOTIFYCALLBACK *callback,
                                                        WPARAM wparam, LPARAM lparam)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    EnterCriticalSection(&This->cs);
    clear_notify(This);
    This->notify_function = callback;
    This->notify_wparam = wparam;
    This->notify_lparam = lparam;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_SetNotifyCallbackInterface(ISpVoice *iface, ISpNotifyCallback *callback,
                                                         WPARAM wparam, LPARAM lparam)
{
    FIXME("(%p, %p, %Ix, %Ix): stub.\n", iface, callback, wparam, lparam);

    return E_NOTIMPL;
}

static HRESULT WINAPI spvoice_SetNotifyWin32Event(ISpVoice *iface)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    EnterCriticalSection(&This->cs);
    clear_notify(This);
    This->notify_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_WaitForNotifyEvent(ISpVoice *iface, DWORD milliseconds)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);
    HANDLE event;

    TRACE("(%p, %ld).\n", iface, milliseconds);

    if (!(event = This->notify_event)) return SPERR_UNINITIALIZED;
    return WaitForSingleObject(event, milliseconds) == WAIT_OBJECT_0 ? S_OK : S_FALSE;
}

static HANDLE WINAPI spvoice_GetNotifyEventHandle(ISpVoice *iface)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    return This->notify_event;
}

static HRESULT WINAPI spvoice_SetInterest(ISpVoice *iface, ULONGLONG event, ULONGLONG queued)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %s, %s).\n", iface, wine_dbgstr_longlong(event), wine_dbgstr_longlong(queued));

    if (queued & ~event) return E_INVALIDARG;

    EnterCriticalSection(&This->cs);
    This->interest = event;
    This->queued = queued;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_GetEvents(ISpVoice *iface, ULONG count, SPEVENT *array, ULONG *fetched)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);
    ULONG copied;

    TRACE("(%p, %lu, %p, %p).\n", iface, count, array, fetched);

    if (!array && count) return E_POINTER;

    EnterCriticalSection(&This->cs);
    copied = min(count, This->event_count);
    memcpy(array, This->events, copied * sizeof(*array));
    This->event_count -= copied;
    memmove(This->events, This->events + copied, This->event_count * sizeof(*array));
    LeaveCriticalSection(&This->cs);

    if (fetched) *fetched = copied;
    return copied == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI spvoice_GetInfo(ISpVoice *iface, SPEVENTSOURCEINFO *info)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %p).\n", iface, info);

    if (!info) return E_POINTER;

    EnterCriticalSection(&This->cs);
    info->ullEventInterest = This->interest;
    info->ullQueuedInterest = This->queued;
    info->ulCount = This->event_count;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_SetOutput(ISpVoice *iface, IUnknown *unk, BOOL allow_format_changes)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);
    ISpStreamFormat *stream = NULL;
    ISpObjectToken *token = NULL;
    HRESULT hr;

    TRACE("(%p, %p, %d).\n", iface, unk, allow_format_changes);

    if (FAILED(hr = async_start_queue(&This->queue)))
        return hr;

    if (!unk)
    {
        /* TODO: Create the default SpAudioOut token here once SpMMAudioEnum is implemented. */
        if (FAILED(hr = CoCreateInstance(&CLSID_SpMMAudioOut, NULL, CLSCTX_INPROC_SERVER,
                                         &IID_ISpStreamFormat, (void **)&stream)))
            return hr;
    }
    else
    {
        if (FAILED(IUnknown_QueryInterface(unk, &IID_ISpStreamFormat, (void **)&stream)))
        {
            if (FAILED(IUnknown_QueryInterface(unk, &IID_ISpObjectToken, (void **)&token)))
                return E_INVALIDARG;
        }
    }

    if (!stream)
    {
        hr = ISpObjectToken_CreateInstance(token, NULL, CLSCTX_ALL, &IID_ISpStreamFormat, (void **)&stream);
        ISpObjectToken_Release(token);
        if (FAILED(hr))
            return hr;
    }

    EnterCriticalSection(&This->cs);

    if (This->output)
        ISpStreamFormat_Release(This->output);
    This->output = stream;

    This->allow_format_changes = allow_format_changes;

    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_GetOutputObjectToken(ISpVoice *iface, ISpObjectToken **token)
{
    FIXME("(%p, %p): stub.\n", iface, token);

    return E_NOTIMPL;
}

static HRESULT WINAPI spvoice_GetOutputStream(ISpVoice *iface, ISpStreamFormat **stream)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %p).\n", iface, stream);

    if (!stream) return E_POINTER;

    EnterCriticalSection(&This->cs);
    if ((*stream = This->output)) ISpStreamFormat_AddRef(*stream);
    LeaveCriticalSection(&This->cs);

    return *stream ? S_OK : S_FALSE;
}

static HRESULT pause_voice(struct speech_voice *This, BOOL pause)
{
    ISpAudio *audio;
    HRESULT hr = S_OK;

    EnterCriticalSection(&This->cs);
    This->paused = pause;
    if (This->output && async_wait_queue_empty(&This->queue, 0) != WAIT_OBJECT_0 &&
        SUCCEEDED(ISpStreamFormat_QueryInterface(This->output, &IID_ISpAudio, (void **)&audio)))
    {
        hr = ISpAudio_SetState(audio, pause ? SPAS_PAUSE : SPAS_RUN, 0);
        ISpAudio_Release(audio);
    }
    LeaveCriticalSection(&This->cs);
    return hr;
}

static HRESULT WINAPI spvoice_Pause(ISpVoice *iface)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    return pause_voice(This, TRUE);
}

static HRESULT WINAPI spvoice_Resume(ISpVoice *iface)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    return pause_voice(This, FALSE);
}

static HRESULT WINAPI spvoice_SetVoice(ISpVoice *iface, ISpObjectToken *token)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);
    WCHAR *id = NULL, *old_id = NULL;
    HRESULT hr;

    TRACE("(%p, %p).\n", iface, token);

    if (!token)
    {
        if (FAILED(hr = create_default_token(SPCAT_VOICES, &token)))
            return hr;
    }
    else
        ISpObjectToken_AddRef(token);

    EnterCriticalSection(&This->cs);

    if (This->engine_token &&
        SUCCEEDED(ISpObjectToken_GetId(token, &id)) &&
        SUCCEEDED(ISpObjectToken_GetId(This->engine_token, &old_id)) &&
        !wcscmp(id, old_id))
    {
        ISpObjectToken_Release(token);
        goto done;
    }

    if (This->engine_token)
        ISpObjectToken_Release(This->engine_token);
    This->engine_token = token;

    if (This->engine)
    {
        ISpTTSEngine_Release(This->engine);
        This->engine = NULL;
    }

done:
    LeaveCriticalSection(&This->cs);
    CoTaskMemFree(id);
    CoTaskMemFree(old_id);
    return S_OK;
}

static HRESULT WINAPI spvoice_GetVoice(ISpVoice *iface, ISpObjectToken **token)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %p).\n", iface, token);

    if (!token)
        return E_POINTER;

    EnterCriticalSection(&This->cs);

    if (!This->engine_token)
    {
        LeaveCriticalSection(&This->cs);
        return create_default_token(SPCAT_VOICES, token);
    }

    ISpObjectToken_AddRef(This->engine_token);
    *token = This->engine_token;

    LeaveCriticalSection(&This->cs);

    return S_OK;
}

struct async_result
{
    HANDLE done;
    HRESULT hr;
};

struct speak_task
{
    struct async_task task;
    struct async_result *result;

    struct speech_voice *voice;
    ISpTTSEngine *engine;
    SPVTEXTFRAG *frag_list;
    ISpTTSEngineSite *site;
    DWORD flags;
};

static void free_frag_list(SPVTEXTFRAG *frag)
{
    SPVTEXTFRAG *next;

    while (frag)
    {
        next = frag->pNext;
        free(frag);
        frag = next;
    }
}

static HRESULT setup_resampler(struct resampler *rs, const WAVEFORMATEX *in_wfx, const WAVEFORMATEX *out_wfx)
{
    WORD tag = out_wfx->wFormatTag;

    TRACE("Resampling TTS engine output\n");
    TRACE("  in_wfx:  %s\n", debugstr_wfx(in_wfx));
    TRACE("to\n");
    TRACE("  out_wfx: %s\n", debugstr_wfx(out_wfx));

    memset(rs, 0, sizeof(*rs));
    memcpy(&rs->in, in_wfx, min(sizeof(rs->in), sizeof(*in_wfx) + in_wfx->cbSize));
    memcpy(&rs->out, out_wfx, min(sizeof(rs->out), sizeof(*out_wfx) + out_wfx->cbSize));

    if (tag == WAVE_FORMAT_EXTENSIBLE)
        tag = rs->out.SubFormat.Data1;
    rs->out_float = tag == WAVE_FORMAT_IEEE_FLOAT;
    rs->pos = 1.0;

    if (in_wfx->wFormatTag != WAVE_FORMAT_PCM || in_wfx->wBitsPerSample != 16 ||
        in_wfx->nChannels < 1 || in_wfx->nChannels > 2 || !in_wfx->nSamplesPerSec || !out_wfx->nSamplesPerSec)
        return SPERR_UNSUPPORTED_FORMAT;
    if (rs->out_float ? out_wfx->wBitsPerSample != 32 :
        tag != WAVE_FORMAT_PCM || (out_wfx->wBitsPerSample != 8 && out_wfx->wBitsPerSample != 16))
        return SPERR_UNSUPPORTED_FORMAT;
    return S_OK;
}

static HRESULT set_output_format(struct speech_voice *voice, GUID *fmtid, WAVEFORMATEX **engine_wfx,
                                 BOOL *use_resampler, struct resampler *resampler)
{
    GUID output_fmtid;
    WAVEFORMATEX *output_wfx = NULL;
    ISpAudio *audio = NULL;
    HRESULT hr;

    if (FAILED(hr = ISpStreamFormat_GetFormat(voice->output, &output_fmtid, &output_wfx)))
        return hr;
    if (FAILED(hr = ISpTTSEngine_GetOutputFormat(voice->engine, &output_fmtid, output_wfx, fmtid, engine_wfx)))
        goto done;
    if (!IsEqualGUID(fmtid, &SPDFID_WaveFormatEx))
    {
        hr = E_INVALIDARG;
        goto done;
    }

    *use_resampler = FALSE;

    if (memcmp(output_wfx, *engine_wfx, sizeof(WAVEFORMATEX)) ||
        memcmp(output_wfx + 1, *engine_wfx + 1, output_wfx->cbSize))
    {
        if (voice->allow_format_changes &&
            SUCCEEDED(ISpStreamFormat_QueryInterface(voice->output, &IID_ISpAudio, (void **)&audio)))
        {
            hr = ISpAudio_SetFormat(audio, &SPDFID_WaveFormatEx, *engine_wfx);
            if (hr == SPERR_UNSUPPORTED_FORMAT)
                *use_resampler = TRUE;
        }
        else
            *use_resampler = TRUE;

        if (*use_resampler)
            hr = setup_resampler(resampler, *engine_wfx, output_wfx);
    }

done:
    CoTaskMemFree(output_wfx);
    if (audio) ISpAudio_Release(audio);
    return hr;
}

/* Tell the program that something happened (PawOS) */
static void notify_program(struct speech_voice *This)
{
    ISpNotifySink *sink;
    SPNOTIFYCALLBACK *function;
    HWND hwnd;
    UINT msg;
    WPARAM wparam;
    LPARAM lparam;

    EnterCriticalSection(&This->cs);
    if ((sink = This->notify_sink)) ISpNotifySink_AddRef(sink);
    function = This->notify_function;
    hwnd = This->notify_hwnd;
    msg = This->notify_msg;
    wparam = This->notify_wparam;
    lparam = This->notify_lparam;
    if (This->notify_event) SetEvent(This->notify_event);
    LeaveCriticalSection(&This->cs);

    if (sink)
    {
        ISpNotifySink_Notify(sink);
        ISpNotifySink_Release(sink);
    }
    if (function) function(wparam, lparam);
    if (hwnd) PostMessageW(hwnd, msg, wparam, lparam);
}

static void add_event(struct speech_voice *This, WORD id, ULONG stream_num, WPARAM wparam, LPARAM lparam)
{
    SPEVENT *event;
    BOOL notify;

    EnterCriticalSection(&This->cs);
    notify = !!(This->interest & ((ULONGLONG)1 << id));
    if (notify && (This->queued & ((ULONGLONG)1 << id)))
    {
        if (This->event_count == ARRAY_SIZE(This->events))
            memmove(This->events, This->events + 1, --This->event_count * sizeof(*This->events));
        event = &This->events[This->event_count++];
        memset(event, 0, sizeof(*event));
        event->eEventId = id;
        event->ulStreamNum = stream_num;
        event->wParam = wparam;
        event->lParam = lparam;
    }
    LeaveCriticalSection(&This->cs);

    if (notify) notify_program(This);
}

static void speak_proc(struct async_task *task)
{
    struct speak_task *speak_task = (struct speak_task *)task;
    struct speech_voice *This = speak_task->voice;
    struct tts_engine_site *site = impl_from_ISpTTSEngineSite(speak_task->site);
    GUID fmtid;
    WAVEFORMATEX *wfx = NULL;
    ISpAudio *audio = NULL;
    HRESULT hr;

    TRACE("(%p).\n", task);

    EnterCriticalSection(&This->cs);

    /* Update ulCurrentStream tracking now, before doing any work — per MSDN
     * SPVOICESTATUS.ulCurrentStream reports the stream currently being
     * processed, and sticks at the last processed value once idle. */
    This->last_stream_num = site->stream_num;

    if (This->actions & SPVES_ABORT)
    {
        LeaveCriticalSection(&This->cs);
        hr = S_OK;
        goto done;
    }

    if (FAILED(hr = set_output_format(This, &fmtid, &wfx, &site->use_resampler, &site->resampler)))
    {
        LeaveCriticalSection(&This->cs);
        ERR("failed setting output format: %#lx.\n", hr);
        goto done;
    }

    if (SUCCEEDED(ISpStreamFormat_QueryInterface(This->output, &IID_ISpAudio, (void **)&audio)))
        hr = ISpAudio_SetState(audio, This->paused ? SPAS_PAUSE : SPAS_RUN, 0);

    /* PawOS: without sound, don't wait for the end of it */
    if (FAILED(hr))
    {
        LeaveCriticalSection(&This->cs);
        ERR("failed to open the sound output: %#lx.\n", hr);
        goto done;
    }

    This->actions = SPVES_RATE | SPVES_VOLUME;

    LeaveCriticalSection(&This->cs);

    add_event(This, SPEI_START_INPUT_STREAM, site->stream_num, 0, 0);

    hr = ISpTTSEngine_Speak(speak_task->engine, speak_task->flags, &fmtid, wfx, speak_task->frag_list, speak_task->site);
    if (SUCCEEDED(hr))
    {
        ISpStreamFormat_Commit(This->output, STGC_DEFAULT);
        if (audio)
            WaitForSingleObject(ISpAudio_EventHandle(audio), INFINITE);
    }
    else
        WARN("ISpTTSEngine_Speak failed: %#lx.\n", hr);

done:
    if (audio)
    {
        ISpAudio_SetState(audio, SPAS_CLOSED, 0);
        ISpAudio_Release(audio);
    }
    CoTaskMemFree(wfx);
    EnterCriticalSection(&This->cs);
    This->last_hr = hr;
    LeaveCriticalSection(&This->cs);
    add_event(This, SPEI_END_INPUT_STREAM, site->stream_num, 0, 0);
    ISpTTSEngine_Release(speak_task->engine);
    free_frag_list(speak_task->frag_list);
    ISpTTSEngineSite_Release(speak_task->site);

    if (speak_task->result)
    {
        speak_task->result->hr = hr;
        SetEvent(speak_task->result->done);
    }
}

static HRESULT ttsenginesite_create(struct speech_voice *voice, ULONG stream_num, ISpTTSEngineSite **site);

static HRESULT WINAPI spvoice_Speak(ISpVoice *iface, const WCHAR *contents, DWORD flags, ULONG *stream_num_out)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);
    ISpTTSEngineSite *site = NULL;
    ISpTTSEngine *engine = NULL;
    SPVTEXTFRAG *frag_list;
    BOOL async, purge, persist_xml;
    DWORD parse_flag, nlp_flags;
    BOOL xml;
    struct speak_task *speak_task = NULL;
    struct async_result *result = NULL;
    size_t contents_len;
    ULONG stream_num;
    HRESULT hr;

    TRACE("(%p, %p, %#lx, %p).\n", iface, contents, flags, stream_num_out);

    async = flags & SPF_ASYNC;
    purge = flags & SPF_PURGEBEFORESPEAK;
    persist_xml = flags & SPF_PERSIST_XML;
    parse_flag = flags & SPF_PARSE_MASK;
    nlp_flags = flags & SPF_NLP_MASK;

    xml = FALSE;
    if ((flags & SPF_IS_XML) && (flags & SPF_IS_NOT_XML))
        return E_INVALIDARG;
    else if (flags & SPF_IS_XML)
        xml = TRUE;
    else if (!(flags & SPF_IS_NOT_XML))
    {
        if (contents)
        {
            const WCHAR *c = contents;

            while (*c && isxmlspace(*c)) c++;
            xml = *c == '<';
        }
    }

    if (parse_flag == SPF_PARSE_MASK)
        return E_INVALIDARG;

    flags &= ~(SPF_ASYNC | SPF_PURGEBEFORESPEAK | SPF_IS_XML | SPF_IS_NOT_XML | SPF_PERSIST_XML |
               SPF_PARSE_MASK | SPF_NLP_MASK);
    if (flags)
    {
        FIXME("flags %#lx not implemented.\n", flags);
        return E_NOTIMPL;
    }

    if (purge)
    {
        ISpAudio *audio;

        EnterCriticalSection(&This->cs);

        This->actions = SPVES_ABORT;
        if (This->output && SUCCEEDED(ISpStreamFormat_QueryInterface(This->output, &IID_ISpAudio, (void **)&audio)))
        {
            ISpAudio_SetState(audio, SPAS_CLOSED, 0);
            ISpAudio_Release(audio);
        }

        LeaveCriticalSection(&This->cs);

        async_empty_queue(&This->queue);

        EnterCriticalSection(&This->cs);
        This->actions = SPVES_CONTINUE;
        LeaveCriticalSection(&This->cs);

        if (!contents || !*contents)
            return S_OK;
    }
    else if (!contents)
        return E_POINTER;

    if (!This->output)
    {
        /* Create a new output stream with the default output. */
        if (FAILED(hr = ISpVoice_SetOutput(iface, NULL, TRUE)))
            return hr;
    }

    if (xml)
    {
        if (FAILED(hr = parse_sapi_xml(contents, parse_flag, persist_xml, &This->state, &frag_list)))
            return hr;
    }
    else
    {
        contents_len = wcslen(contents);

        if (!(frag_list = malloc(sizeof(*frag_list) + (contents_len + 1) * sizeof(WCHAR))))
            return E_OUTOFMEMORY;

        memcpy(frag_list + 1, contents, (contents_len + 1) * sizeof(WCHAR));
        memcpy(&frag_list->State, &This->state, sizeof(This->state));

        frag_list->pNext           = NULL;
        frag_list->State.eAction   = SPVA_Speak;
        frag_list->pTextStart      = (WCHAR *)(frag_list + 1);
        frag_list->ulTextLen       = contents_len;
        frag_list->ulTextSrcOffset = 0;
    }

    EnterCriticalSection(&This->cs);

    if (!This->engine_token)
    {
        /* Set the engine token to default. */
        if (FAILED(hr = ISpVoice_SetVoice(iface, NULL)))
        {
            LeaveCriticalSection(&This->cs);
            goto fail;
        }
    }

    if (!This->engine &&
        FAILED(hr = ISpObjectToken_CreateInstance(This->engine_token, NULL, CLSCTX_ALL, &IID_ISpTTSEngine, (void **)&This->engine)))
    {
        LeaveCriticalSection(&This->cs);
        ERR("Failed to create engine: %#lx.\n", hr);
        goto fail;
    }
    engine = This->engine;
    ISpTTSEngine_AddRef(engine);

    LeaveCriticalSection(&This->cs);

    stream_num = InterlockedIncrement(&This->cur_stream_num);
    if (FAILED(hr = ttsenginesite_create(This, stream_num, &site)))
    {
        FIXME("Failed to create ttsenginesite: %#lx.\n", hr);
        goto fail;
    }

    if (!(speak_task = malloc(sizeof(*speak_task))))
    {
        hr = E_OUTOFMEMORY;
        goto fail;
    }

    speak_task->task.proc = speak_proc;
    speak_task->result    = NULL;
    speak_task->voice     = This;
    speak_task->engine    = engine;
    speak_task->frag_list = frag_list;
    speak_task->site      = site;
    speak_task->flags     = nlp_flags;

    if (!async)
    {
        if (!(result = malloc(sizeof(*result))))
        {
            hr = E_OUTOFMEMORY;
            goto fail;
        }
        result->hr = E_FAIL;
        result->done = CreateEventW(NULL, FALSE, FALSE, NULL);
        speak_task->result = result;
    }

    if (FAILED(hr = async_queue_task(&This->queue, (struct async_task *)speak_task)))
    {
        WARN("Failed to queue task: %#lx.\n", hr);
        goto fail;
    }

    if (stream_num_out)
        *stream_num_out = stream_num;

    if (async)
        return S_OK;
    else
    {
        WaitForSingleObject(result->done, INFINITE);
        hr = result->hr;
        CloseHandle(result->done);
        free(result);
        return hr;
    }

fail:
    if (site) ISpTTSEngineSite_Release(site);
    if (engine) ISpTTSEngine_Release(engine);
    free_frag_list(frag_list);
    free(speak_task);
    if (result)
    {
        CloseHandle(result->done);
        free(result);
    }
    return hr;
}

static HRESULT WINAPI spvoice_SpeakStream(ISpVoice *iface, IStream *stream, DWORD flags, ULONG *number)
{
    FIXME("(%p, %p, %#lx, %p): stub.\n", iface, stream, flags, number);

    return E_NOTIMPL;
}

static HRESULT WINAPI spvoice_GetStatus(ISpVoice *iface, SPVOICESTATUS *status, WCHAR **bookmark)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %p, %p).\n", iface, status, bookmark);

    if (bookmark) *bookmark = NULL;

    /* Windows accepts a NULL status pointer as a no-op returning S_OK. */
    if (!status) return S_OK;

    memset(status, 0, sizeof(*status));

    EnterCriticalSection(&This->cs);
    status->ulCurrentStream    = This->last_stream_num;
    status->ulLastStreamQueued = This->cur_stream_num;
    status->hrLastResult       = This->last_hr;
    status->dwRunningState     = (async_wait_queue_empty(&This->queue, 0) == WAIT_OBJECT_0) ?
                                 SPRS_DONE : SPRS_IS_SPEAKING;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_Skip(ISpVoice *iface, const WCHAR *type, LONG items, ULONG *skipped)
{
    FIXME("(%p, %s, %ld, %p): stub.\n", iface, debugstr_w(type), items, skipped);

    return E_NOTIMPL;
}

static HRESULT WINAPI spvoice_SetPriority(ISpVoice *iface, SPVPRIORITY priority)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %d).\n", iface, priority);

    if (priority != SPVPRI_NORMAL && priority != SPVPRI_ALERT && priority != SPVPRI_OVER)
        return E_INVALIDARG;

    EnterCriticalSection(&This->cs);
    This->priority = priority;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_GetPriority(ISpVoice *iface, SPVPRIORITY *priority)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %p).\n", iface, priority);

    if (!priority) return E_POINTER;

    EnterCriticalSection(&This->cs);
    *priority = This->priority;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_SetAlertBoundary(ISpVoice *iface, SPEVENTENUM boundary)
{
    FIXME("(%p, %d): stub.\n", iface, boundary);

    return E_NOTIMPL;
}

static HRESULT WINAPI spvoice_GetAlertBoundary(ISpVoice *iface, SPEVENTENUM *boundary)
{
    FIXME("(%p, %p): stub.\n", iface, boundary);

    return E_NOTIMPL;
}

static HRESULT WINAPI spvoice_SetRate(ISpVoice *iface, LONG rate)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %ld).\n", iface, rate);

    EnterCriticalSection(&This->cs);
    This->rate = rate;
    This->actions |= SPVES_RATE;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_GetRate(ISpVoice *iface, LONG *rate)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %p).\n", iface, rate);

    EnterCriticalSection(&This->cs);
    *rate = This->rate;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_SetVolume(ISpVoice *iface, USHORT volume)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %d).\n", iface, volume);

    if (volume > 100)
        return E_INVALIDARG;

    EnterCriticalSection(&This->cs);
    This->volume = volume;
    This->actions |= SPVES_VOLUME;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_GetVolume(ISpVoice *iface, USHORT *volume)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p, %p).\n", iface, volume);

    EnterCriticalSection(&This->cs);
    *volume = This->volume;
    LeaveCriticalSection(&This->cs);

    return S_OK;
}

static HRESULT WINAPI spvoice_WaitUntilDone(ISpVoice *iface, ULONG timeout)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);
    HRESULT hr;

    TRACE("(%p, %ld).\n", iface, timeout);

    hr = async_wait_queue_empty(&This->queue, timeout);

    if (hr == WAIT_OBJECT_0) return S_OK;
    else if (hr == WAIT_TIMEOUT) return S_FALSE;
    return hr;
}

static HRESULT WINAPI spvoice_SetSyncSpeakTimeout(ISpVoice *iface, ULONG timeout)
{
    FIXME("(%p, %ld): stub.\n", iface, timeout);

    return E_NOTIMPL;
}

static HRESULT WINAPI spvoice_GetSyncSpeakTimeout(ISpVoice *iface, ULONG *timeout)
{
    FIXME("(%p, %p): stub.\n", iface, timeout);

    return E_NOTIMPL;
}

static HANDLE WINAPI spvoice_SpeakCompleteEvent(ISpVoice *iface)
{
    struct speech_voice *This = impl_from_ISpVoice(iface);

    TRACE("(%p).\n", iface);

    if (FAILED(async_start_queue(&This->queue))) return NULL;
    return This->queue.empty;
}

static HRESULT WINAPI spvoice_IsUISupported(ISpVoice *iface, const WCHAR *type, void *extra,
                                            ULONG count, BOOL *supported)
{
    FIXME("(%p, %p, %p, %ld, %p): stub.\n", iface, type, extra, count, supported);

    return E_NOTIMPL;
}

static HRESULT WINAPI spvoice_DisplayUI(ISpVoice *iface, HWND parent, const WCHAR *title,
                                        const WCHAR *type, void *extra, ULONG count)
{
    FIXME("(%p, %p, %p, %p, %p, %ld): stub.\n", iface, parent, title, type, extra, count);

    return E_NOTIMPL;
}

static const ISpVoiceVtbl spvoice_vtbl =
{
    spvoice_QueryInterface,
    spvoice_AddRef,
    spvoice_Release,
    spvoice_SetNotifySink,
    spvoice_SetNotifyWindowMessage,
    spvoice_SetNotifyCallbackFunction,
    spvoice_SetNotifyCallbackInterface,
    spvoice_SetNotifyWin32Event,
    spvoice_WaitForNotifyEvent,
    spvoice_GetNotifyEventHandle,
    spvoice_SetInterest,
    spvoice_GetEvents,
    spvoice_GetInfo,
    spvoice_SetOutput,
    spvoice_GetOutputObjectToken,
    spvoice_GetOutputStream,
    spvoice_Pause,
    spvoice_Resume,
    spvoice_SetVoice,
    spvoice_GetVoice,
    spvoice_Speak,
    spvoice_SpeakStream,
    spvoice_GetStatus,
    spvoice_Skip,
    spvoice_SetPriority,
    spvoice_GetPriority,
    spvoice_SetAlertBoundary,
    spvoice_GetAlertBoundary,
    spvoice_SetRate,
    spvoice_GetRate,
    spvoice_SetVolume,
    spvoice_GetVolume,
    spvoice_WaitUntilDone,
    spvoice_SetSyncSpeakTimeout,
    spvoice_GetSyncSpeakTimeout,
    spvoice_SpeakCompleteEvent,
    spvoice_IsUISupported,
    spvoice_DisplayUI
};

/* ISpTTSEngineSite interface */
static HRESULT WINAPI ttsenginesite_QueryInterface(ISpTTSEngineSite *iface, REFIID iid, void **obj)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);

    TRACE("(%p, %s %p).\n", iface, debugstr_guid(iid), obj);

    if (IsEqualIID(iid, &IID_IUnknown) ||
        IsEqualIID(iid, &IID_ISpTTSEngineSite))
        *obj = &This->ISpTTSEngineSite_iface;
    else
    {
        *obj = NULL;
        FIXME("interface %s not implemented.\n", debugstr_guid(iid));
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*obj);
    return S_OK;
}

static ULONG WINAPI ttsenginesite_AddRef(ISpTTSEngineSite *iface)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);
    ULONG ref = InterlockedIncrement(&This->ref);

    TRACE("(%p): ref=%lu.\n", iface, ref);

    return ref;
}

static ULONG WINAPI ttsenginesite_Release(ISpTTSEngineSite *iface)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);

    ULONG ref = InterlockedDecrement(&This->ref);

    TRACE("(%p): ref=%lu.\n", iface, ref);

    if (!ref)
    {
        if (This->voice) ISpeechVoice_Release(&This->voice->ISpeechVoice_iface);
        free(This);
    }

    return ref;
}

static HRESULT WINAPI ttsenginesite_AddEvents(ISpTTSEngineSite *iface, const SPEVENT *events, ULONG count)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);
    ULONG i;

    TRACE("(%p, %p, %ld).\n", iface, events, count);

    for (i = 0; i < count; i++)
        add_event(This->voice, events[i].eEventId, This->stream_num, events[i].wParam, 0);

    return S_OK;
}

static HRESULT WINAPI ttsenginesite_GetEventInterest(ISpTTSEngineSite *iface, ULONGLONG *interest)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);

    TRACE("(%p, %p).\n", iface, interest);

    if (!interest) return E_POINTER;
    *interest = This->voice->interest;
    return S_OK;
}

static DWORD WINAPI ttsenginesite_GetActions(ISpTTSEngineSite *iface)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);
    DWORD actions;

    TRACE("(%p).\n", iface);

    EnterCriticalSection(&This->voice->cs);
    actions = This->voice->actions;
    LeaveCriticalSection(&This->voice->cs);

    return actions;
}

static HRESULT resample_engine_output(struct tts_engine_site *This, const void *buf, ULONG cb, ULONG *cb_written)
{
    struct resampler *rs = &This->resampler;
    const WAVEFORMATEX *in = &rs->in.Format, *out = &rs->out.Format;
    const short *samples = buf;
    size_t count = cb / (in->nChannels * sizeof(short)), index, used = 0;
    double step = (double)in->nSamplesPerSec / out->nSamplesPerSec, fraction, value;
    BYTE data[4096];
    HRESULT hr = S_OK;
    WORD ch, src;

    /* Sample 0 is the last one of the previous piece, so that pieces join without a click */
    for (; SUCCEEDED(hr) && (index = (size_t)rs->pos) < count; rs->pos += step)
    {
        fraction = rs->pos - index;
        for (ch = 0; ch < out->nChannels; ch++)
        {
            src = min(ch, in->nChannels - 1);
            value = index ? samples[(index - 1) * in->nChannels + src] : rs->last[src];
            value += (samples[index * in->nChannels + src] - value) * fraction;

            if (rs->out_float)
                *(float *)(data + used) = (float)(value / 32768.0);
            else if (out->wBitsPerSample == 16)
                *(short *)(data + used) = (short)value;
            else
                data[used] = (BYTE)((int)value / 256 + 128);
            used += out->wBitsPerSample / 8;
        }
        if (used + out->nChannels * sizeof(float) > sizeof(data))
        {
            hr = ISpStreamFormat_Write(This->voice->output, data, used, NULL);
            used = 0;
        }
    }
    if (SUCCEEDED(hr) && used)
        hr = ISpStreamFormat_Write(This->voice->output, data, used, NULL);

    if (count)
    {
        rs->pos -= count;
        for (ch = 0; ch < in->nChannels; ch++)
            rs->last[ch] = samples[(count - 1) * in->nChannels + ch];
    }

    if (cb_written)
        *cb_written = SUCCEEDED(hr) ? cb : 0;

    return hr;
}

static HRESULT WINAPI ttsenginesite_Write(ISpTTSEngineSite *iface, const void *buf, ULONG cb, ULONG *cb_written)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);

    TRACE("(%p, %p, %ld, %p).\n", iface, buf, cb, cb_written);

    if (!This->voice->output)
        return SPERR_UNINITIALIZED;

    if (This->use_resampler)
        return resample_engine_output(This, buf, cb, cb_written);

    return ISpStreamFormat_Write(This->voice->output, buf, cb, cb_written);
}

static HRESULT WINAPI ttsenginesite_GetRate(ISpTTSEngineSite *iface, LONG *rate)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);

    TRACE("(%p, %p).\n", iface, rate);

    EnterCriticalSection(&This->voice->cs);
    *rate = This->voice->rate;
    This->voice->actions &= ~SPVES_RATE;
    LeaveCriticalSection(&This->voice->cs);

    return S_OK;
}

static HRESULT WINAPI ttsenginesite_GetVolume(ISpTTSEngineSite *iface, USHORT *volume)
{
    struct tts_engine_site *This = impl_from_ISpTTSEngineSite(iface);

    TRACE("(%p, %p).\n", iface, volume);

    EnterCriticalSection(&This->voice->cs);
    *volume = This->voice->volume;
    This->voice->actions &= ~SPVES_VOLUME;
    LeaveCriticalSection(&This->voice->cs);

    return S_OK;
}

static HRESULT WINAPI ttsenginesite_GetSkipInfo(ISpTTSEngineSite *iface, SPVSKIPTYPE *type, LONG *skip_count)
{
    FIXME("(%p, %p, %p): stub.\n", iface, type, skip_count);

    return E_NOTIMPL;
}

static HRESULT WINAPI ttsenginesite_CompleteSkip(ISpTTSEngineSite *iface, LONG num_skipped)
{
    FIXME("(%p, %ld): stub.\n", iface, num_skipped);

    return E_NOTIMPL;
}

static const ISpTTSEngineSiteVtbl ttsenginesite_vtbl =
{
    ttsenginesite_QueryInterface,
    ttsenginesite_AddRef,
    ttsenginesite_Release,
    ttsenginesite_AddEvents,
    ttsenginesite_GetEventInterest,
    ttsenginesite_GetActions,
    ttsenginesite_Write,
    ttsenginesite_GetRate,
    ttsenginesite_GetVolume,
    ttsenginesite_GetSkipInfo,
    ttsenginesite_CompleteSkip
};

static HRESULT ttsenginesite_create(struct speech_voice *voice, ULONG stream_num, ISpTTSEngineSite **site)
{
    struct tts_engine_site *This = malloc(sizeof(*This));

    if (!This) return E_OUTOFMEMORY;

    This->ISpTTSEngineSite_iface.lpVtbl = &ttsenginesite_vtbl;

    This->ref = 1;
    This->voice = voice;
    This->stream_num = stream_num;
    This->use_resampler = FALSE;

    ISpeechVoice_AddRef(&This->voice->ISpeechVoice_iface);

    *site = &This->ISpTTSEngineSite_iface;

    return S_OK;
}

/* IConnectionPointContainer interface */
static HRESULT WINAPI container_QueryInterface(IConnectionPointContainer *iface, REFIID iid, void **obj)
{
    struct speech_voice *This = impl_from_IConnectionPointContainer(iface);

    TRACE("(%p, %s %p).\n", iface, debugstr_guid(iid), obj);

    return ISpeechVoice_QueryInterface(&This->ISpeechVoice_iface, iid, obj);
}

static ULONG WINAPI container_AddRef(IConnectionPointContainer *iface)
{
    struct speech_voice *This = impl_from_IConnectionPointContainer(iface);

    TRACE("(%p).\n", iface);

    return ISpeechVoice_AddRef(&This->ISpeechVoice_iface);
}

static ULONG WINAPI container_Release(IConnectionPointContainer *iface)
{
    struct speech_voice *This = impl_from_IConnectionPointContainer(iface);

    TRACE("(%p).\n", iface);

    return ISpeechVoice_Release(&This->ISpeechVoice_iface);
}

static HRESULT WINAPI container_EnumConnectionPoints(IConnectionPointContainer *iface,
                                                     IEnumConnectionPoints **enum_cp)
{
    FIXME("(%p, %p): stub.\n", iface, enum_cp);

    return E_NOTIMPL;
}

static HRESULT WINAPI container_FindConnectionPoint(IConnectionPointContainer *iface, REFIID riid,
                                                    IConnectionPoint **cp)
{
    FIXME("(%p, %s, %p): stub.\n", iface, debugstr_guid(riid), cp);

    return E_NOTIMPL;
}

static const IConnectionPointContainerVtbl container_vtbl =
{
    container_QueryInterface,
    container_AddRef,
    container_Release,
    container_EnumConnectionPoints,
    container_FindConnectionPoint
};

HRESULT speech_voice_create(IUnknown *outer, REFIID iid, void **obj)
{
    struct speech_voice *This = calloc(1, sizeof(*This));
    HRESULT hr;

    if (!This) return E_OUTOFMEMORY;
    This->ISpeechVoice_iface.lpVtbl = &speech_voice_vtbl;
    This->ISpVoice_iface.lpVtbl = &spvoice_vtbl;
    This->IConnectionPointContainer_iface.lpVtbl = &container_vtbl;
    This->ref = 1;

    This->output = NULL;
    This->allow_format_changes = TRUE;
    This->engine_token = NULL;
    This->engine = NULL;
    This->cur_stream_num = 0;
    This->actions = SPVES_CONTINUE;
    This->volume = 100;
    This->rate = 0;
    This->last_stream_num = 0;
    This->last_hr = S_OK;
    This->priority = SPVPRI_NORMAL;

    This->interest = This->queued = ((ULONGLONG)1 << SPEI_START_INPUT_STREAM) | ((ULONGLONG)1 << SPEI_END_INPUT_STREAM);

    memset(&This->state, 0, sizeof(This->state));
    This->state.Volume = 100;

    memset(&This->queue, 0, sizeof(This->queue));

    InitializeCriticalSection(&This->cs);

    hr = ISpeechVoice_QueryInterface(&This->ISpeechVoice_iface, iid, obj);

    ISpeechVoice_Release(&This->ISpeechVoice_iface);
    return hr;
}
