/* around CH SECONDS : tone on one of eight channels through WASAPI; prints what the device offers. around switch 0|1 : surround sound */
#define COBJMACROS
#define INITGUID
#include <initguid.h>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ks.h>
#include <ksmedia.h>
#include <math.h>
#include <stdio.h>
#include "audioengine.h"   /* sdk/include/reactos/libs/audiosrv */
#define CK(x) do{HRESULT h_=(x);if(FAILED(h_)){printf("FAIL %s = %08lx\n",#x,h_);return 1;}}while(0)
static int sw(int on){
 HANDLE p=CreateFileW(AE_PIPE_NAME,GENERIC_READ|FILE_WRITE_DATA,0,0,OPEN_EXISTING,0,0);if(p==INVALID_HANDLE_VALUE){printf("no pipe %lu\n",GetLastError());return 1;}
 for(int i=0;i<(on<0?1:2);i++){AE_REQUEST q={AE_VERSION};AE_REPLY r;DWORD d;q.Op=i?AeSetSurround:AeHello;q.Index=i?on:GetCurrentProcessId();
  if(!WriteFile(p,&q,sizeof q,&d,0)||!ReadFile(p,&r,sizeof r,&d,0)||d!=sizeof r){printf("pipe %lu\n",GetLastError());return 1;}
  printf("status %08lx surround %lu device %ls\n",r.Status,r.Surround,r.Session.Name);}
 CloseHandle(p);return 0;}
int main(int n,char**a){
 if(n>2&&!strcmp(a[1],"switch"))return sw(atoi(a[2]));
 int ch=n>1?atoi(a[1]):0,s=n>2?atoi(a[2]):3;
 IMMDeviceEnumerator*en;IMMDevice*d;IAudioClient*c;IAudioRenderClient*rc;WAVEFORMATEX*m;
 CK(CoInitializeEx(0,COINIT_MULTITHREADED));CK(CoCreateInstance(&CLSID_MMDeviceEnumerator,0,CLSCTX_ALL,&IID_IMMDeviceEnumerator,(void**)&en));
 CK(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en,eRender,eConsole,&d));CK(IMMDevice_Activate(d,&IID_IAudioClient,CLSCTX_ALL,0,(void**)&c));
 CK(IAudioClient_GetMixFormat(c,&m));printf("mix %u channels mask %lx %lu Hz\n",m->nChannels,((WAVEFORMATEXTENSIBLE*)m)->dwChannelMask,m->nSamplesPerSec);
 WAVEFORMATEXTENSIBLE f={{WAVE_FORMAT_EXTENSIBLE,8,48000,48000*32,32,32,22},{32},0x63f,{3,0,16,{128,0,0,170,0,56,155,113}}};WAVEFORMATEX*o=0;
 printf("7.1 supported: %08lx\n",IAudioClient_IsFormatSupported(c,AUDCLNT_SHAREMODE_SHARED,&f.Format,&o));
 CK(IAudioClient_Initialize(c,AUDCLNT_SHAREMODE_SHARED,0,1000000,0,&f.Format,0));UINT32 sz,p;CK(IAudioClient_GetBufferSize(c,&sz));
 CK(IAudioClient_GetService(c,&IID_IAudioRenderClient,(void**)&rc));long long t=0,tot=48000LL*s;int st=0;
 while(t<tot){CK(IAudioClient_GetCurrentPadding(c,&p));UINT32 k=sz-p;if(k>tot-t)k=tot-t;
  if(k){float*b;CK(IAudioRenderClient_GetBuffer(rc,k,(BYTE**)&b));memset(b,0,k*32);for(UINT32 i=0;i<k;i++,t++)b[i*8+ch]=.25f*sin(2*M_PI*1000*t/48000.);CK(IAudioRenderClient_ReleaseBuffer(rc,k,0));}
  if(!st){st=1;CK(IAudioClient_Start(c));}Sleep(15);}
 Sleep(400);printf("around done channel %d\n",ch);return 0;}
