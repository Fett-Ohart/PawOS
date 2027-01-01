/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only
 * PURPOSE:     Records from the PC's microphone, as games and browsers do (WASAPI), and says which tones it heard:
 *              btrec SECONDS [HZ...]    x86_64-w64-mingw32-gcc -O2 -o btrec.exe btrec.c -lole32 -luuid
 */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

int main(int c, char **v)
{
    IMMDeviceEnumerator *e; IMMDevice *d; IAudioClient *a; IAudioCaptureClient *k; WAVEFORMATEX *f;
    int i, n = 0, Seconds = c > 1 ? atoi(v[1]) : 5, Room, First = -1;
    DWORD t0;
    HRESULT r;
    float *All, Loud = 0;
    double q;

    CoInitializeEx(NULL, 0);
    CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&e);
    r = IMMDeviceEnumerator_GetDefaultAudioEndpoint(e, eCapture, eConsole, &d);
    if (r) { printf("no microphone (%lx)\n", r); return 1; }
    IMMDevice_Activate(d, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&a);
    IAudioClient_GetMixFormat(a, &f);
    if ((r = IAudioClient_Initialize(a, AUDCLNT_SHAREMODE_SHARED, 0, 5000000, 0, f, NULL)) || (r = IAudioClient_GetService(a, &IID_IAudioCaptureClient, (void **)&k)) || (r = IAudioClient_Start(a)))
    { printf("can't record (%lx)\n", r); return 1; }
    Room = f->nSamplesPerSec * Seconds;
    All = calloc(Room, 4);
    for (t0 = GetTickCount(); n < Room && GetTickCount() - t0 < (DWORD)Seconds * 1000 + 6000; Sleep(10))
    {
        BYTE *b; UINT32 m; DWORD x;
        while (!IAudioCaptureClient_GetBuffer(k, &b, &m, &x, NULL, NULL) && m)
        {
            for (i = 0; i < (int)m && n < Room; i++, n++)
            {
                All[n] = x & AUDCLNT_BUFFERFLAGS_SILENT ? 0 : ((float *)b)[i * f->nChannels];
                if (First < 0 && fabs(All[n]) > 0.01) { First = GetTickCount() - t0; }
            }
            IAudioCaptureClient_ReleaseBuffer(k, m);
        }
    }
    IAudioClient_Stop(a);
    printf("recorded %d of %d samples in %lu ms, first sound after %d ms", n, Room, GetTickCount() - t0, First);
    i = n > (int)f->nSamplesPerSec * 2 ? n - f->nSamplesPerSec : 0; /* the last second */
    { int Begin = i, h; for (; i < n; i++) if (fabs(All[i]) > Loud) Loud = fabs(All[i]);
      for (h = 2; h < c; h++) { double s = 0, o = 0, w = 6.283185307 * atoi(v[h]) / f->nSamplesPerSec; for (i = Begin; i < n; i++) { s += All[i] * sin(w * i); o += All[i] * cos(w * i); }
        q = 2 * sqrt(s * s + o * o) / (n - Begin + 1); printf(", %s Hz: %d", v[h], (int)(q * 32768)); } }
    printf(", loudest %d\n", (int)(Loud * 32768));
    return 0;
}
