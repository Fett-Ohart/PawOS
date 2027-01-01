/* stands in for Media Foundation: XAudio2 only needs it for compressed WMA sound. Says "not implemented". GPL-2.0-or-later */
#include <windows.h>
#define N(f) __declspec(dllexport) HRESULT WINAPI f(void){return E_NOTIMPL;}
#ifdef RW
N(MFCreateSourceReaderFromURL)
#else
N(MFCreateAttributes) N(MFCreateMediaType) N(MFCreateMemoryBuffer) N(MFCreateSample) N(MFStartup) N(MFShutdown)
#endif
