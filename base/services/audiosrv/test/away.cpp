// Says once a second how loud the speakers are in a recording. GPL-2.0-or-later. Prints to COM1 (OutputDebugString).
// x86_64-w64-mingw32-g++-posix -O2 -static -mwindows base/services/audiosrv/test/away.cpp -o away.exe -lole32 -luuid
// Play something, run it, switch to another user and back: it has to turn silent while its user is away.
#include <initguid.h>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <cstdio>
#include <cmath>
int WINAPI WinMain(HINSTANCE,HINSTANCE,LPSTR,int){
 char who[100]="?",line[200];DWORD l=sizeof who;GetUserNameA(who,&l);CoInitializeEx(0,COINIT_MULTITHREADED);
 IMMDeviceEnumerator*e=0;IMMDevice*d=0;IAudioClient*c=0;IAudioCaptureClient*r=0;WAVEFORMATEX*f=0;HRESULT h=CoCreateInstance(__uuidof(MMDeviceEnumerator),0,CLSCTX_ALL,__uuidof(IMMDeviceEnumerator),(void**)&e);
 if(SUCCEEDED(h))h=e->GetDefaultAudioEndpoint(eRender,eConsole,&d);if(SUCCEEDED(h))h=d->Activate(__uuidof(IAudioClient),CLSCTX_ALL,0,(void**)&c);if(SUCCEEDED(h))h=c->GetMixFormat(&f);
 if(SUCCEEDED(h))h=c->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_LOOPBACK,5000000,0,f,0);if(SUCCEEDED(h))h=c->GetService(__uuidof(IAudioCaptureClient),(void**)&r);if(SUCCEEDED(h))h=c->Start();
 if(FAILED(h)){snprintf(line,200,"AWAY %s can't record: %lx\n",who,h);OutputDebugStringA(line);return 1;}
 for(;;){float p=0;unsigned got=0;for(int i=0;i<50;i++){Sleep(20);UINT32 n;BYTE*b;DWORD fl;UINT64 a,q;while(SUCCEEDED(r->GetNextPacketSize(&n))&&n&&SUCCEEDED(r->GetBuffer(&b,&n,&fl,&a,&q))){for(UINT32 k=0;k<n*f->nChannels;k++)p=fmaxf(p,fabsf(((float*)b)[k]));got+=n;r->ReleaseBuffer(n);}}
  snprintf(line,200,"AWAY %s hears %.3f (%u)\n",who,p,got);OutputDebugStringA(line);}
}
