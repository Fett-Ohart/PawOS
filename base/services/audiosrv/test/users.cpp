// Tests who may do what with PawOS's sound engine. GPL-2.0-or-later.
// x86_64-w64-mingw32-g++-posix -O2 -static -Isdk/include/reactos/libs/audiosrv base/services/audiosrv/test/users.cpp -o users.exe -lnetapi32
// Run users.exe as an administrator. It makes the account "earwig", tries with it, and removes it again.
#include <windows.h>
#include <lm.h>
#include <cstdio>
#include <cstdarg>
#define C_ASSERT_(x) static_assert(x,"")
#include "audioengine.h"
static int bad; static const wchar_t *USER_=L"earwig",*PASS=L"Ear-Wig-2027!";
static void say(const char*f,...){char b[500];va_list a;va_start(a,f);vsnprintf(b,500,f,a);va_end(a);printf("%s\n",b);fflush(stdout);char c[520];snprintf(c,520,"USERS %s\n",b);OutputDebugStringA(c);}
static void ok(bool c,const char*w){if(!c)bad++;say("%s %s",c?"ok  ":"FAIL",w);}
static HANDLE open_(){HANDLE p=INVALID_HANDLE_VALUE;for(int i=0;i<50&&p==INVALID_HANDLE_VALUE;i++){p=CreateFileW(AE_PIPE_NAME,GENERIC_READ|FILE_WRITE_DATA,0,0,OPEN_EXISTING,0,0);if(p==INVALID_HANDLE_VALUE){if(GetLastError()==ERROR_ACCESS_DENIED)break;Sleep(100);}}return p;}
static AE_REPLY ask(HANDLE p,AE_REQUEST r){AE_REPLY a{};DWORD n;r.Version=AE_VERSION;if(!WriteFile(p,&r,sizeof r,&n,0)||!ReadFile(p,&a,sizeof a,&n,0)||n!=sizeof a)a.Status=HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);return a;}
static LONG hello(HANDLE p,DWORD pid){AE_REQUEST r{};r.Op=AeHello;r.Index=pid;return ask(p,r).Status;}
static const GUID MINE={0xbbbb0001,1,1,{1,1,1,1,1,1,1,1}},THEIRS={0xbbbb0002,1,1,{1,1,1,1,1,1,1,1}},SPK=AE_SPEAKERS_ID,MIC=AE_MICROPHONE_ID;
static LONG make(HANDLE p,GUID g,const wchar_t*n){AE_REQUEST r{};r.Op=AeSetDevice;r.Fields=AE_FIELD_NAME|AE_FIELD_KIND;r.Device.Id=g;r.Device.Kind=AE_DEVICE_PLAYS|AE_DEVICE_RECORDS;wcscpy(r.Device.Name,n);return ask(p,r).Status;}
static LONG route(HANDLE p,GUID a,GUID b){AE_REQUEST r{};r.Op=AeSetRoute;r.Route.From=a;r.Route.To=b;r.Route.Volume=1;return ask(p,r).Status;}
static LONG simple(HANDLE p,ULONG op,GUID g){AE_REQUEST r{};r.Op=op;r.Device.Id=g;return ask(p,r).Status;}
static LONG stream(HANDLE p,ULONG flow,ULONG loop){AE_REQUEST r{};r.Op=AeOpenStream;r.Session.Flow=flow;r.Loopback=loop;r.Frames=4800;r.Channels=2;return ask(p,r).Status;}
static bool sees(HANDLE p,GUID g){for(int i=0;i<999;i++){AE_REQUEST r{};r.Op=AeEnumDevice;r.Index=i;AE_REPLY a=ask(p,r);if(FAILED(a.Status))return false;if(!memcmp(&a.Device.Id,&g,sizeof g))return true;}return false;}
static int routes(HANDLE p){for(int i=0;;i++){AE_REQUEST r{};r.Op=AeEnumRoute;r.Index=i;if(FAILED(ask(p,r).Status)||i>999)return i;}}
static bool player(HANDLE p,DWORD pid){for(int i=0;i<999;i++){AE_REQUEST r{};r.Op=AeEnumPlayer;r.Index=i;AE_REPLY a=ask(p,r);if(FAILED(a.Status))return false;if(a.Player.Pid==pid)return true;}return false;}
static LONG quiet(HANDLE p,DWORD pid){AE_REQUEST r{};r.Op=AeSetSession;r.Session.Pid=pid;r.Fields=AE_FIELD_MUTE;r.Session.Mute=1;return ask(p,r).Status;}
static LONG send_(HANDLE p,DWORD pid){AE_REQUEST r{};r.Op=AeSetPlayer;r.Player.Pid=pid;r.Player.Wanted=MIC;r.Player.Wanted=SPK;return ask(p,r).Status;}
// PawOS doesn't always give back a handle of the new program, so it says itself how it went
static HANDLE good_,bad_;
static int tell(){HANDLE e=OpenEventW(EVENT_MODIFY_STATE,FALSE,bad?L"UsersTestBad":L"UsersTestGood");if(!e)say("     no event %lu",GetLastError());SetEvent(e);return bad;}
static int waitfor(){HANDLE h[2]={good_,bad_};return WaitForMultipleObjects(2,h,FALSE,60000);}
// As another person: users.exe other PID-OF-THE-FIRST
static int other(DWORD first){
 HANDLE q=open_();ok(q!=INVALID_HANDLE_VALUE,"other: may connect");ok(FAILED(hello(q,first)),"other: can't pretend to be the first one's program");CloseHandle(q);
 HANDLE p=open_();ok(hello(p,GetCurrentProcessId())!=HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE),"other: may say hello");
 ok(!sees(p,MINE),"other: doesn't see the first one's channel");ok(!routes(p),"other: sees none of the routes");
 ok(FAILED(simple(p,AeUseDevice,MINE)),"other: can't record from it");ok(FAILED(simple(p,AeDeleteDevice,MINE)),"other: can't delete it");ok(FAILED(simple(p,AeSetDefault,MINE)),"other: can't use it as default");
 ok(FAILED(route(p,MIC,MINE)),"other: can't route into it");ok(FAILED(route(p,MINE,SPK)),"other: can't route out of it");
 ok(!player(p,first),"other: doesn't see the first one's program");ok(FAILED(quiet(p,first)),"other: can't mute it");ok(FAILED(send_(p,first)),"other: can't send it elsewhere");
 ok(SUCCEEDED(make(p,MINE,L"Same id, other person")),"other: may have a channel with the same id");ok(SUCCEEDED(make(p,THEIRS,L"Earwig's")),"other: and one of their own");ok(SUCCEEDED(simple(p,AeSetDefault,THEIRS)),"other: with a default of their own");
 CloseHandle(p);return tell();}
// In a sandbox: users.exe box PID-OF-THE-FIRST
static int box(DWORD first){
 HANDLE p=open_();ok(p!=INVALID_HANDLE_VALUE,"sandbox: may connect");LONG h=hello(p,GetCurrentProcessId());say("     hello %lx",h);
 ok(FAILED(make(p,THEIRS,L"From the box")),"sandbox: can't make a channel");ok(FAILED(route(p,MIC,SPK)),"sandbox: can't route");ok(FAILED(simple(p,AeSetDefault,MINE)),"sandbox: can't change the default");ok(FAILED(simple(p,AeDeleteDevice,MINE)),"sandbox: can't delete");ok(FAILED(quiet(p,first)),"sandbox: can't mute another program");
 ok(SUCCEEDED(stream(p,0,0)),"sandbox: may play");CloseHandle(p);return tell();}
int main(int argc,char**argv){
 if(argc>2&&!strcmp(argv[1],"other"))return other(atoi(argv[2]));
 if(argc>2&&!strcmp(argv[1],"box"))return box(atoi(argv[2]));
 if(argc>1)freopen(argv[1],"w",stdout);
 wchar_t me[MAX_PATH],cmd[MAX_PATH+50];GetModuleFileNameW(0,me,MAX_PATH);
 SECURITY_DESCRIPTOR d;InitializeSecurityDescriptor(&d,1);SetSecurityDescriptorDacl(&d,TRUE,0,FALSE);SECURITY_ATTRIBUTES at{sizeof at,&d,FALSE};good_=CreateEventW(&at,FALSE,FALSE,L"UsersTestGood");bad_=CreateEventW(&at,FALSE,FALSE,L"UsersTestBad");
 HANDLE p=open_(),s=open_();say("     hello %lx %lx",hello(p,GetCurrentProcessId()),hello(s,GetCurrentProcessId()));
 ok(SUCCEEDED(make(p,MINE,L"Private test")),"make a channel");ok(SUCCEEDED(route(p,MINE,SPK)),"route it");ok(SUCCEEDED(stream(s,0,0)),"play");ok(player(p,GetCurrentProcessId()),"see the own program");
 {HANDLE m=open_();hello(m,GetCurrentProcessId());ok(SUCCEEDED(stream(m,1,0)),"may record");CloseHandle(m);}
 USER_INFO_1 u{};u.usri1_name=(LPWSTR)USER_;u.usri1_password=(LPWSTR)PASS;u.usri1_priv=USER_PRIV_USER;u.usri1_flags=UF_SCRIPT|UF_DONT_EXPIRE_PASSWD;DWORD e;NET_API_STATUS n=NetUserAdd(0,1,(BYTE*)&u,&e);say("     account: %lu",n);
 LOCALGROUP_MEMBERS_INFO_3 g{(LPWSTR)USER_};NetLocalGroupAddMembers(0,L"Users",3,(BYTE*)&g,1);
 STARTUPINFOW si{sizeof si};PROCESS_INFORMATION pi{};
 swprintf(cmd,MAX_PATH+50,L"\"%ls\" other %lu",me,GetCurrentProcessId());
 HANDLE t;
 if(CreateProcessWithLogonW(USER_,L".",PASS,LOGON_WITH_PROFILE,0,cmd,0,0,L"C:\\",&si,&pi))ok(!waitfor(),"the other person got nothing");
 else{ok(false,"start as the other person");say("     error %lu",GetLastError());}
 say("     over the network");
 if(LogonUserW(USER_,L".",PASS,LOGON32_LOGON_NETWORK,LOGON32_PROVIDER_DEFAULT,&t)){ImpersonateLoggedOnUser(t);HANDLE q=CreateFileW(AE_PIPE_NAME,GENERIC_READ|FILE_WRITE_DATA,0,0,OPEN_EXISTING,0,0);DWORD x=GetLastError();RevertToSelf();ok(q==INVALID_HANDLE_VALUE&&x==ERROR_ACCESS_DENIED,"a visitor over the network can't connect");say("     error %lu",x);if(q!=INVALID_HANDLE_VALUE)CloseHandle(q);CloseHandle(t);}
 else{ok(false,"sign in over the network");say("     error %lu",GetLastError());}
 {ImpersonateAnonymousToken(GetCurrentThread());HANDLE q=CreateFileW(AE_PIPE_NAME,GENERIC_READ|FILE_WRITE_DATA,0,0,OPEN_EXISTING,0,0);DWORD x=GetLastError();RevertToSelf();ok(q==INVALID_HANDLE_VALUE,"nor one without a name");say("     error %lu",x);if(q!=INVALID_HANDLE_VALUE)CloseHandle(q);}
 {BYTE w[68],us[68],ad[68],me_[200];DWORD a=68,b=68,c;CreateWellKnownSid(WinWorldSid,0,w,&a);CreateWellKnownSid(WinBuiltinUsersSid,0,us,&b);b=68;CreateWellKnownSid(WinBuiltinAdministratorsSid,0,ad,&b);/* owns our programs */OpenProcessToken(GetCurrentProcess(),TOKEN_ALL_ACCESS,&t);GetTokenInformation(t,TokenUser,me_,sizeof me_,&c);
  SID_AND_ATTRIBUTES r[4]={{w,0},{us,0},{ad,0},{((TOKEN_USER*)me_)->User.Sid,0}};HANDLE k;STARTUPINFOW s2{sizeof s2};swprintf(cmd,MAX_PATH+50,L"\"%ls\" box %lu",me,GetCurrentProcessId());
  if(!CreateRestrictedToken(t,0,0,0,0,0,4,r,&k)){ok(false,"make a sandbox");say("     error %lu",GetLastError());}
  else if(!CreateProcessAsUserW(k,0,cmd,0,0,FALSE,0,0,L"C:\\",&s2,&pi)){ok(false,"start in the sandbox");say("     error %lu",GetLastError());}
  else ok(!waitfor(),"the sandbox got nothing");}
 AE_REQUEST r{};r.Op=AeGetDevice;r.Device.Id=MINE;AE_REPLY a=ask(p,r);ok(SUCCEEDED(a.Status)&&!wcscmp(a.Device.Name,L"Private test")&&!(a.Device.Kind&AE_DEVICE_DEFAULT_PLAY),"the channel is as it was");ok(routes(p)==1||routes(p)>1,"and its route");
 r=AE_REQUEST{};r.Op=AeGetSession;a=ask(p,r);ok(!a.Session.Mute,"nobody muted us");
 simple(p,AeDeleteDevice,MINE);NetUserDel(0,USER_);say("%d wrong",bad);return bad;}
