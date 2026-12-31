/* tokencheck : the locked-down tokens Chromium's sandbox (and with it Steam) makes for its helper processes, step by step,
 * and a child process started with each. GPL-2.0-or-later, Rune Paw. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
static void say(const char *f, ...){char b[600];va_list a;va_start(a,f);vsnprintf(b,sizeof b-2,f,a);va_end(a);strcat(b,"\n");OutputDebugStringA(b);printf("%s",b);fflush(stdout);}
#include <sddl.h>
#include <aclapi.h>
#ifndef DISABLE_MAX_PRIVILEGE
#define DISABLE_MAX_PRIVILEGE 1
#endif
static int wrong;
#define T(n,c) do{BOOL ok_=(c);DWORD e_=GetLastError();if(!ok_)wrong++;say("%s  %s (error %lu)",ok_?"ok   ":"WRONG",n,ok_?0:e_);}while(0)
static char b1[4096],b2[4096],b3[4096];
static DWORD level(HANDLE t){DWORD n=0;SetLastError(0);if(!GetTokenInformation(t,TokenIntegrityLevel,b3,sizeof b3,&n))return -1;PSID s=((TOKEN_MANDATORY_LABEL*)b3)->Label.Sid;return *GetSidSubAuthority(s,0);}
static PSID known(WELL_KNOWN_SID_TYPE w){DWORD n=SECURITY_MAX_SID_SIZE;PSID s=malloc(n);CreateWellKnownSid(w,0,s,&n);return s;}
static void level_down(HANDLE t,DWORD rid,const char*n){SID_IDENTIFIER_AUTHORITY a={{0,0,0,0,0,16}};TOKEN_MANDATORY_LABEL l={{0}};AllocateAndInitializeSid(&a,1,rid,0,0,0,0,0,0,0,&l.Label.Sid);l.Label.Attributes=0x20;
 T(n,SetTokenInformation(t,TokenIntegrityLevel,&l,sizeof l));T("  and it reads back",level(t)==rid);}
/* restricted to everything it has: as good as before, but counts as restricted, which the thread of a restricted process needs */
static HANDLE same(HANDLE me){static char g[4096],u[256];DWORD n,i,k=0;SID_AND_ATTRIBUTES r[60]={{0}};HANDLE t=0,o=0;TOKEN_GROUPS*x=(void*)g;GetTokenInformation(me,TokenGroups,g,sizeof g,&n);GetTokenInformation(me,TokenUser,u,sizeof u,&n);
 for(i=0;i<x->GroupCount;i++)if(!(x->Groups[i].Attributes&0x20))r[k++].Sid=x->Groups[i].Sid;r[k++].Sid=((TOKEN_USER*)u)->User.Sid;CreateRestrictedToken(me,0,0,0,0,0,k,r,&t);DuplicateTokenEx(t,TOKEN_ALL_ACCESS,0,SecurityImpersonation,TokenImpersonation,&o);return o;}
static void make(int lockdown){HANDLE me,r,t;DWORD n,i,nd=0,nr=0;SID_AND_ATTRIBUTES deny[60]={{0}},res[8]={{0}};PSID world=known(WinWorldSid),users=known(WinBuiltinUsersSid),inter=known(WinInteractiveSid),restr=known(WinRestrictedCodeSid),null=known(WinNullSid),logon=0;
 say(lockdown?"-- token of a page's process (locked down)":"-- token of the drawing process (limited)");
 T("open own token",OpenProcessToken(GetCurrentProcess(),TOKEN_ALL_ACCESS,&me));T("own integrity level",level(me)!=(DWORD)-1);
 T("groups",GetTokenInformation(me,TokenGroups,b1,sizeof b1,&n));T("logon id",GetTokenInformation(me,TokenLogonSid,b2,sizeof b2,&n)&&((TOKEN_GROUPS*)b2)->GroupCount==1);logon=((TOKEN_GROUPS*)b2)->Groups[0].Sid;
 TOKEN_GROUPS*g=(void*)b1;for(i=0;i<g->GroupCount;i++){if((g->Groups[i].Attributes&0xC0000000)==0xC0000000||(g->Groups[i].Attributes&0x20))continue;if(!lockdown&&(EqualSid(g->Groups[i].Sid,world)||EqualSid(g->Groups[i].Sid,users)||EqualSid(g->Groups[i].Sid,inter)))continue;deny[nd++].Sid=g->Groups[i].Sid;}
 static char u[256];GetTokenInformation(me,TokenUser,u,sizeof u,&n);
 if(lockdown){deny[nd++].Sid=((TOKEN_USER*)u)->User.Sid;res[nr++].Sid=null;}else{res[nr++].Sid=users;res[nr++].Sid=world;res[nr++].Sid=restr;res[nr++].Sid=logon;}
 T("CreateRestrictedToken",CreateRestrictedToken(me,DISABLE_MAX_PRIVILEGE,nd,deny,0,0,nr,res,&r));
 T("copy it",DuplicateHandle(GetCurrentProcess(),r,GetCurrentProcess(),&t,TOKEN_ALL_ACCESS,0,0));T("IsTokenRestricted",IsTokenRestricted(t));
 if(lockdown){TOKEN_PRIVILEGES*p=(void*)b1;T("privileges",GetTokenInformation(t,TokenPrivileges,b1,sizeof b1,&n));for(i=0;i<p->PrivilegeCount;i++)p->Privileges[i].Attributes=SE_PRIVILEGE_REMOVED;T("remove them all",AdjustTokenPrivileges(t,0,p,n,0,0));
  GetTokenInformation(t,TokenPrivileges,b1,sizeof b1,&n);T("  none left",p->PrivilegeCount==0);}
 T("default rights",GetTokenInformation(t,TokenDefaultDacl,b1,sizeof b1,&n));T("  valid",IsValidAcl(((TOKEN_DEFAULT_DACL*)b1)->DefaultDacl));
 EXPLICIT_ACCESSA ea[2]={{GENERIC_ALL,GRANT_ACCESS,0},{GENERIC_ALL,GRANT_ACCESS,0}};BuildTrusteeWithSidA(&ea[0].Trustee,restr);BuildTrusteeWithSidA(&ea[1].Trustee,((TOKEN_USER*)u)->User.Sid);
 PACL acl=0;DWORD e=SetEntriesInAclA(2,ea,((TOKEN_DEFAULT_DACL*)b1)->DefaultDacl,&acl);SetLastError(e);T("SetEntriesInAcl",!e);TOKEN_DEFAULT_DACL d={acl};T("set default rights",SetTokenInformation(t,TokenDefaultDacl,&d,sizeof d));
 level_down(t,lockdown?0:0x1000,"lower the integrity level");
 HANDLE imp;T("copy for a thread",DuplicateTokenEx(t,TOKEN_ALL_ACCESS,0,SecurityImpersonation,TokenImpersonation,&imp));T("  same level",level(imp)==(lockdown?0:0x1000));
 PSECURITY_DESCRIPTOR sd;T("label of the token",!GetSecurityInfo(t,SE_KERNEL_OBJECT,LABEL_SECURITY_INFORMATION,0,0,0,0,&sd));
 char me_[MAX_PATH+20];GetModuleFileNameA(0,me_,MAX_PATH);strcat(me_," child");STARTUPINFOA si={sizeof si};PROCESS_INFORMATION pi={0};
 T("start a child with it",CreateProcessAsUserA(t,0,me_,0,0,0,CREATE_SUSPENDED,0,0,&si,&pi));
 if(pi.hProcess){T("  thread borrows the better token",SetThreadToken(&pi.hThread,imp));if(lockdown)T("  or a token with all its own groups",SetThreadToken(&pi.hThread,same(me)));ResumeThread(pi.hThread);DWORD c=99;WaitForSingleObject(pi.hProcess,20000);GetExitCodeProcess(pi.hProcess,&c);say("       child ended with 0x%lx",c);T("  child ran",c==7);TerminateProcess(pi.hProcess,1);}}
int main(int c,char**v){if(c>1&&!strcmp(v[1],"child"))return 7;make(0);make(1);say("%d wrong",wrong);return wrong;}
