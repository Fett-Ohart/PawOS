// Tests PawOS's made-up sound devices. GPL-2.0-or-later. Prints to stdout and COM1 (OutputDebugString).
// x86_64-w64-mingw32-g++-posix -O2 -static -Isdk/include/reactos/libs/audiosrv base/services/audiosrv/test/channels.cpp -o channels.exe -lole32 -luuid
// channels.exe [file for the results]. Run it twice, with "net stop audiosrv & net start audiosrv" between, to see that all is remembered.
#include <initguid.h>
#include <windows.h>
#include <sddl.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cstdio>
#include <cmath>
#include <vector>
#include <cstdarg>
#define C_ASSERT_(x) static_assert(x,"")
#include "audioengine.h"
static HANDLE pipe_=INVALID_HANDLE_VALUE; static int bad;
static void say(const char*f,...){char b[600];va_list a;va_start(a,f);vsnprintf(b,600,f,a);va_end(a);printf("%s\n",b);fflush(stdout);char c[620];snprintf(c,620,"CHAN %s\n",b);OutputDebugStringA(c);}
static void ok(bool c,const char*w){if(!c)bad++;say("%s %s",c?"ok  ":"FAIL",w);}
static AE_REPLY ask(AE_REQUEST r){AE_REPLY p{};DWORD n;r.Version=AE_VERSION;
 if(pipe_==INVALID_HANDLE_VALUE){for(int i=0;i<50&&pipe_==INVALID_HANDLE_VALUE;i++){pipe_=CreateFileW(AE_PIPE_NAME,GENERIC_READ|FILE_WRITE_DATA,0,0,OPEN_EXISTING,0,0);if(pipe_==INVALID_HANDLE_VALUE)Sleep(100);}
  AE_REQUEST h{};h.Version=AE_VERSION;h.Op=AeHello;h.Index=GetCurrentProcessId();WriteFile(pipe_,&h,sizeof h,&n,0);ReadFile(pipe_,&p,sizeof p,&n,0);}
 WriteFile(pipe_,&r,sizeof r,&n,0);memset(&p,0,sizeof p);if(!ReadFile(pipe_,&p,sizeof p,&n,0)||n!=sizeof p)p.Status=E_FAIL;return p;}
static const GUID MUSIC={0xaaaa0001,1,1,{1,1,1,1,1,1,1,1}},MIX={0xaaaa0002,1,1,{1,1,1,1,1,1,1,1}},MIC={0xaaaa0003,1,1,{1,1,1,1,1,1,1,1}};
static const GUID SPK=AE_SPEAKERS_ID;
static HRESULT dev(GUID g,ULONG k,const wchar_t*n){AE_REQUEST r{};r.Op=AeSetDevice;r.Fields=AE_FIELD_NAME|AE_FIELD_KIND;r.Device.Id=g;r.Device.Kind=k;wcscpy(r.Device.Name,n);return ask(r).Status;}
static HRESULT route(GUID a,GUID b,float v,ULONG m){AE_REQUEST r{};r.Op=AeSetRoute;r.Route.From=a;r.Route.To=b;r.Route.Volume=v;r.Route.Mute=m;return ask(r).Status;}
static float peak(GUID g){AE_REQUEST r{};r.Op=AeGetDevice;r.Device.Id=g;return ask(r).Device.Peak[0];}
static HRESULT def(GUID g){AE_REQUEST r{};r.Op=AeSetDefault;r.Device.Id=g;return ask(r).Status;}
static int count(ULONG op){int i=0;for(;;i++){AE_REQUEST r{};r.Op=op;r.Index=i;if(FAILED(ask(r).Status)||i>999)return i;}}
static IMMDeviceEnumerator*en;
static IMMDevice*find(EDataFlow f,const wchar_t*name){IMMDeviceCollection*c=0;UINT n=0;IMMDevice*got=0;en->EnumAudioEndpoints(f,DEVICE_STATE_ACTIVE,&c);if(c)c->GetCount(&n);
 for(UINT i=0;i<n;i++){IMMDevice*d;c->Item(i,&d);IPropertyStore*s=0;PROPVARIANT v;PropVariantInit(&v);d->OpenPropertyStore(STGM_READ,&s);if(s)s->GetValue(PKEY_Device_FriendlyName,&v);
  if(!name)say("     %s device: %ls",f==eRender?"output":"input",v.vt==VT_LPWSTR?v.pwszVal:L"?");
  if(name&&v.vt==VT_LPWSTR&&!wcscmp(v.pwszVal,name))got=d;}
 return got;}
struct Out{IAudioClient*c=0;IAudioRenderClient*r=0;WAVEFORMATEX*f=0;UINT32 size=0;double ph=0;HANDLE t=0;volatile bool stop=false;
 bool open(IMMDevice*d){if(!d||FAILED(d->Activate(__uuidof(IAudioClient),CLSCTX_ALL,0,(void**)&c)))return false;c->GetMixFormat(&f);if(FAILED(c->Initialize(AUDCLNT_SHAREMODE_SHARED,0,2000000,0,f,0)))return false;c->GetService(__uuidof(IAudioRenderClient),(void**)&r);c->GetBufferSize(&size);t=CreateThread(0,0,run,this,0,0);return true;}
 static DWORD WINAPI run(void*p){Out*o=(Out*)p;bool st=false;while(!o->stop){UINT32 pad=0;o->c->GetCurrentPadding(&pad);UINT32 n=o->size-pad;BYTE*b;if(n&&SUCCEEDED(o->r->GetBuffer(n,&b))){float*s=(float*)b;for(UINT32 i=0;i<n;i++){float v=(float)(0.5*sin(o->ph));o->ph+=2*3.14159265358979*440/o->f->nSamplesPerSec;for(int c=0;c<o->f->nChannels;c++)*s++=v;}o->r->ReleaseBuffer(n,0);}if(!st){o->c->Start();st=true;}Sleep(20);}o->c->Stop();return 0;}
 void close(){stop=true;WaitForSingleObject(t,2000);r->Release();c->Release();}};
static void hear(IMMDevice*d,float&pk,float&hz,DWORD flags=0,int ms=1500){pk=hz=-1;IAudioClient*c=0;IAudioCaptureClient*r=0;WAVEFORMATEX*f;if(!d||FAILED(d->Activate(__uuidof(IAudioClient),CLSCTX_ALL,0,(void**)&c)))return;c->GetMixFormat(&f);
 HRESULT h=c->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,5000000,0,f,0);if(FAILED(h)){say("init %lx",h);return;}c->GetService(__uuidof(IAudioCaptureClient),(void**)&r);c->Start();std::vector<float>all;DWORD t=GetTickCount();
 while(GetTickCount()-t<(DWORD)ms){Sleep(20);UINT32 n;BYTE*b;DWORD fl;UINT64 a,q;while(SUCCEEDED(r->GetNextPacketSize(&n))&&n&&SUCCEEDED(r->GetBuffer(&b,&n,&fl,&a,&q))){for(UINT32 i=0;i<n;i++)all.push_back((fl&AUDCLNT_BUFFERFLAGS_SILENT)?0:((float*)b)[i*f->nChannels]);r->ReleaseBuffer(n);}}
 c->Stop();r->Release();c->Release();size_t from=all.size()/3;pk=0;int up=0;for(size_t i=from+1;i<all.size();i++){pk=fmaxf(pk,fabsf(all[i]));if(all[i-1]<0&&all[i]>=0)up++;}hz=all.size()>from?up*(float)f->nSamplesPerSec/(all.size()-from):0;say("     heard peak %.3f, %.0f Hz, %u samples",pk,hz,(unsigned)all.size());}
int main(int argc,char**argv){
 if(argc>1){FILE*f=freopen(argv[1],"w",stdout);(void)f;}
 say("start");CoInitializeEx(0,COINIT_MULTITHREADED);CoCreateInstance(__uuidof(MMDeviceEnumerator),0,CLSCTX_ALL,__uuidof(IMMDeviceEnumerator),(void**)&en);
 say("     %d devices, %d routes from before",count(AeEnumDevice),count(AeEnumRoute));
 bool again=count(AeEnumRoute)>=3; if(again)say("ok   remembered from last time");
 ok(SUCCEEDED(dev(MUSIC,AE_DEVICE_PLAYS,L"Music test")),"make an output");ok(SUCCEEDED(dev(MIX,0,L"Mix test")),"make a hidden mix");ok(SUCCEEDED(dev(MIC,AE_DEVICE_RECORDS,L"Mix mic test")),"make a mic");
 ok(SUCCEEDED(route(MUSIC,SPK,1,0)),"music to speakers");ok(SUCCEEDED(route(MUSIC,MIX,.5f,0)),"music to mix at half");ok(SUCCEEDED(route(MIX,MIC,1,0)),"mix to mic");
 ok(FAILED(route(MIC,MUSIC,1,0)),"no circles");
 find(eRender,0);find(eCapture,0);IMMDevice*m=find(eRender,L"Music test"),*i=find(eCapture,L"Mix mic test");ok(m&&i,"programs see both");ok(!find(eRender,L"Mix test"),"the mix is hidden");
 float p,h;Out o;ok(o.open(m),"play a tone into music");Sleep(700);
 hear(i,p,h);ok(fabs(p-.25)<.02&&fabs(h-440)<8,"the mic hears the tone at half");
 hear(m,p,h,AUDCLNT_STREAMFLAGS_LOOPBACK);ok(fabs(p-.5)<.03&&fabs(h-440)<8,"listening in on music");
 {// Somebody else at the screen (see SeatThread in devices.c). Needs an administrator.
  HKEY k;wchar_t was[200]={},me[200]={};DWORD n=sizeof was;BYTE u[200];DWORD c;HANDLE t;static const wchar_t*K=L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon\\Seat";
  if(RegCreateKeyExW(HKEY_LOCAL_MACHINE,K,0,0,0,KEY_ALL_ACCESS,0,&k,0))say("     no administrator, so not tried with somebody else at the screen");
  else{bool had=!RegQueryValueExW(k,L"ActiveUser",0,0,(BYTE*)was,&n);auto set=[&](const wchar_t*w){RegSetValueExW(k,L"ActiveUser",0,REG_SZ,(const BYTE*)w,(DWORD)(wcslen(w)+1)*2);Sleep(500);};
   OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&t);GetTokenInformation(t,TokenUser,u,sizeof u,&c);LPWSTR x;ConvertSidToStringSidW(((TOKEN_USER*)u)->User.Sid,&x);wcscpy(me,x);
   set(L"S-1-5-21-1-2-3-1001");hear(i,p,h,0,900);ok(p>=0&&p<.001,"somebody else is at the screen: silence");set(L"");hear(m,p,h,AUDCLNT_STREAMFLAGS_LOOPBACK,900);ok(p>=0&&p<.001,"the welcome screen: silence");
   set(me);hear(i,p,h);ok(fabs(p-.25)<.02,"back at the screen: heard again");if(had)set(was);else RegDeleteValueW(k,L"ActiveUser");RegCloseKey(k);}}
 ok(peak(MUSIC)>.3,"music's meter moves");
 route(MUSIC,MIX,.5f,1);Sleep(100);hear(i,p,h,0,900);ok(p>=0&&p<.001,"a muted route is silent");route(MUSIC,MIX,.5f,0);
 int players=0;for(int k=0;;k++){AE_REQUEST r{};r.Op=AeEnumPlayer;r.Index=k;AE_REPLY a=ask(r);if(FAILED(a.Status)||k>99)break;if(a.Player.Pid==GetCurrentProcessId()&&a.Player.Flow==0){players++;ok(IsEqualGUID(a.Player.Device,MUSIC),"the program is on music");
   r.Op=AeSetPlayer;r.Player=a.Player;r.Player.Wanted=SPK;ok(SUCCEEDED(ask(r).Status),"send it to the speakers");Sleep(100);hear(i,p,h,0,900);ok(p>=0&&p<.001,"it left music");r.Player.Wanted=GUID{};ok(SUCCEEDED(ask(r).Status),"let it go");}}
 ok(players==1,"one program");o.close();
 ok(SUCCEEDED(def(MUSIC)),"music is the default");IMMDevice*d=0;LPWSTR a=0,b=0;en->GetDefaultAudioEndpoint(eRender,eConsole,&d);if(d)d->GetId(&a);m->GetId(&b);ok(a&&b&&!wcscmp(a,b),"programs hear of it");
 {Out q;ok(q.open(d),"tone to the default");Sleep(500);hear(i,p,h);ok(fabs(p-.25)<.02,"it went to music");
  ok(SUCCEEDED(def(SPK)),"speakers are the default");q.close();}
 say("done, %d wrong",bad);return bad;}
