/* PawOS check: the ways programs wait for a connection. netcheck IP PORT. GPL-2.0-or-later, Rune Paw. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include "common.h"
static struct sockaddr_in to;static int bad;
static void res(int ok,const char*n,double t,long e){say("%s %s: %.0f ms, error %ld",ok?"right":"WRONG",n,t*1000,e);bad+=!ok;}
static SOCKET mk(int nb){SOCKET s=WSASocketA(AF_INET,SOCK_STREAM,6,0,0,WSA_FLAG_OVERLAPPED);u_long o=1;if(nb)ioctlsocket(s,FIONBIO,&o);return s;}
static const char req[]="GET / HTTP/1.0\r\n\r\n";
int main(int c,char**v){AddVectoredExceptionHandler(1,crash);WSADATA w;WSAStartup(0x202,&w);to.sin_family=AF_INET;to.sin_addr.s_addr=inet_addr(v[1]);to.sin_port=htons(atoi(v[2]));double t;int r;char b[200];
 {t=now();SOCKET s=mk(0);r=connect(s,(void*)&to,sizeof to);res(!r,"plain connect",now()-t,r?WSAGetLastError():0);closesocket(s);}
 {t=now();SOCKET s=mk(1);connect(s,(void*)&to,sizeof to);fd_set f,x;FD_ZERO(&f);FD_SET(s,&f);x=f;struct timeval tv={5,0};r=select(0,0,&f,&x,&tv);res(r==1&&FD_ISSET(s,&f),"connect, then select",now()-t,WSAGetLastError());
  t=now();FD_ZERO(&f);FD_SET(s,&f);tv.tv_sec=1;r=select(0,0,&f,0,&tv);res(r==1,"select for writing again",now()-t,r);closesocket(s);}
 {t=now();SOCKET s=mk(0);HANDLE e=WSACreateEvent();WSAEventSelect(s,e,FD_CONNECT|FD_READ|FD_WRITE|FD_CLOSE);connect(s,(void*)&to,sizeof to);r=WSAWaitForMultipleEvents(1,&e,0,5000,0);WSANETWORKEVENTS n={0};WSAEnumNetworkEvents(s,e,&n);res(r==0&&(n.lNetworkEvents&FD_CONNECT),"WSAEventSelect connect",now()-t,n.lNetworkEvents);
  t=now();r=1;if(!(n.lNetworkEvents&FD_WRITE)){r=WSAWaitForMultipleEvents(1,&e,0,3000,0)==0;WSAEnumNetworkEvents(s,e,&n);r=r&&(n.lNetworkEvents&FD_WRITE);}res(r,"WSAEventSelect write",now()-t,n.lNetworkEvents);
  t=now();send(s,req,sizeof req-1,0);r=WSAWaitForMultipleEvents(1,&e,0,5000,0);WSAEnumNetworkEvents(s,e,&n);res(r==0&&(n.lNetworkEvents&(FD_READ|FD_CLOSE)),"WSAEventSelect answer",now()-t,n.lNetworkEvents);closesocket(s);}
 {t=now();SOCKET s=mk(1);WSAPOLLFD p={s,POLLOUT};connect(s,(void*)&to,sizeof to);INT(WINAPI*poll)(WSAPOLLFD*,ULONG,INT)=(void*)GetProcAddress(GetModuleHandleA("ws2_32"),"WSAPoll");if(poll){r=poll(&p,1,5000);res(r==1&&(p.revents&POLLOUT),"connect, then WSAPoll",now()-t,r<0?WSAGetLastError():p.revents);}else res(0,"WSAPoll isn't there",0,0);closesocket(s);}
 {t=now();SOCKET s=mk(0);HANDLE io=CreateIoCompletionPort((HANDLE)s,0,7,0);struct sockaddr_in a={AF_INET};bind(s,(void*)&a,sizeof a);LPFN_CONNECTEX ce=0;GUID g=WSAID_CONNECTEX;DWORD n=0;r=WSAIoctl(s,SIO_GET_EXTENSION_FUNCTION_POINTER,&g,sizeof g,&ce,sizeof ce,&n,0,0);res(!r&&ce,"ConnectEx is there",0,WSAGetLastError());
  if(ce){WSAOVERLAPPED o={0},*po=0;ULONG_PTR k=0;r=ce(s,(void*)&to,sizeof to,0,0,&n,&o);long e=WSAGetLastError();res(r||e==ERROR_IO_PENDING,"ConnectEx starts",now()-t,r?0:e);r=GetQueuedCompletionStatus(io,&n,&k,&po,5000);res(r&&po==&o&&k==7,"ConnectEx finishes through a completion port",now()-t,GetLastError());
   r=setsockopt(s,SOL_SOCKET,SO_UPDATE_CONNECT_CONTEXT,0,0);res(!r,"SO_UPDATE_CONNECT_CONTEXT",0,WSAGetLastError());
   WSABUF q={sizeof req-1,(char*)req};memset(&o,0,sizeof o);t=now();r=WSASend(s,&q,1,&n,0,&o,0);po=0;r=GetQueuedCompletionStatus(io,&n,&k,&po,5000);res(r&&n==sizeof req-1,"WSASend through a completion port",now()-t,GetLastError());
   q.buf=b;q.len=sizeof b;DWORD fl=0;memset(&o,0,sizeof o);t=now();r=WSARecv(s,&q,1,&n,&fl,&o,0);po=0;r=GetQueuedCompletionStatus(io,&n,&k,&po,8000);res(r&&po==&o,"WSARecv through a completion port",now()-t,r?(long)n:(long)GetLastError());}closesocket(s);}
 {t=now();SOCKET s=mk(0);HANDLE io=CreateIoCompletionPort(INVALID_HANDLE_VALUE,0,0,0);CreateIoCompletionPort((HANDLE)s,io,9,0);struct sockaddr_in a={AF_INET};bind(s,(void*)&a,sizeof a);LPFN_CONNECTEX ce=0;GUID g=WSAID_CONNECTEX;DWORD n=0;WSAIoctl(s,SIO_GET_EXTENSION_FUNCTION_POINTER,&g,sizeof g,&ce,sizeof ce,&n,0,0);WSAOVERLAPPED o={0};
  BOOL(WINAPI*gq)(HANDLE,LPOVERLAPPED_ENTRY,ULONG,PULONG,DWORD,BOOL)=(void*)GetProcAddress(GetModuleHandleA("kernel32"),"GetQueuedCompletionStatusEx");OVERLAPPED_ENTRY en[8]={0};ULONG k=0;
  if(ce&&gq){ce(s,(void*)&to,sizeof to,0,0,&n,&o);r=gq(io,en,8,&k,5000,FALSE);res(r&&k==1&&en[0].lpOverlapped==&o&&en[0].lpCompletionKey==9,"ConnectEx and GetQueuedCompletionStatusEx",now()-t,r?(long)k:(long)GetLastError());}else res(0,"GetQueuedCompletionStatusEx is there",0,0);closesocket(s);}
 say("netcheck: %d wrong",bad);return bad;}
