/* AcceptEx as real servers (and Steam) use it: with a completion port, the addresses read by
 * GetAcceptExSockaddrs, the first words in the buffer, and callers who were there first.
 * Prints one line per check and "acceptex: N wrong". Runs on Windows and Wine too. */
#include <winsock2.h>
#include <mswsock.h>
#include <stdio.h>
#include <string.h>
static int bad;
static void ck(int ok,const char*w){char b[200];if(!ok)bad++;sprintf(b,"%s %s (error %d)\n",ok?"ok   ":"WRONG",w,WSAGetLastError());fputs(b,stdout);if(!ok)OutputDebugStringA(b);WSASetLastError(0);}
static struct sockaddr_in h;static SOCKET l;static HANDLE p;static LPFN_ACCEPTEX ax;static LPFN_GETACCEPTEXSOCKADDRS ga;
#define ROOM (sizeof(struct sockaddr_in)+16)
static SOCKET mk(void){return socket(AF_INET,SOCK_STREAM,0);}
static void one(int data,int first,int event,const char*n){
 char w[120],buf[256];OVERLAPPED o={0};DWORD got=0;SOCKET c=mk(),a=mk();int port=0,L;struct sockaddr_in me;
#define SAY(x) (sprintf(w,"%s: %s",n,x),w)
 memset(buf,0xEE,sizeof buf);WSASetLastError(0);if(event)o.hEvent=CreateEvent(0,1,0,0);
 if(first){connect(c,(void*)&h,sizeof h);send(c,"hello",5,0);Sleep(100);}
 BOOL r=ax(l,a,buf,data,ROOM,ROOM,&got,&o);ck(r||WSAGetLastError()==ERROR_IO_PENDING,SAY("AcceptEx"));
 if(!first){Sleep(50);ck(!connect(c,(void*)&h,sizeof h),SAY("connect"));send(c,"hello",5,0);}
 ULONG_PTR k=0;OVERLAPPED*q=0;DWORD m=0;BOOL g=GetQueuedCompletionStatus(p,&m,&k,&q,3000);ck(g&&q==&o&&k==7,SAY("the port tells of it"));
 if(event)ck(WaitForSingleObject(o.hEvent,0)==0,SAY("the event is set"));
 if(!g){CancelIo((HANDLE)l);closesocket(c);closesocket(a);Sleep(100);return;}
 ck(m==(data?5u:0u),SAY("bytes reported"));if(data)ck(!memcmp(buf,"hello",5),SAY("the first words are in front"));
 L=sizeof me;getsockname(c,(void*)&me,&L);port=me.sin_port;
 struct sockaddr_in*lo=0,*re=0;int ll=-1,rl=-1;ga(buf,data,ROOM,ROOM,(void*)&lo,&ll,(void*)&re,&rl);
 sprintf(w,"%s: address lengths %d and %d",n,ll,rl);ck(ll==16&&rl==16,w);
 ck(lo&&lo->sin_family==AF_INET&&lo->sin_port==h.sin_port&&lo->sin_addr.s_addr==h.sin_addr.s_addr,SAY("our own address"));
 ck(re&&re->sin_family==AF_INET&&re->sin_port==port&&re->sin_addr.s_addr==h.sin_addr.s_addr,SAY("the caller's address"));
 ck(!setsockopt(a,SOL_SOCKET,SO_UPDATE_ACCEPT_CONTEXT,(char*)&l,sizeof l),SAY("SO_UPDATE_ACCEPT_CONTEXT"));
 int v=1;ck(!setsockopt(a,IPPROTO_TCP,TCP_NODELAY,(char*)&v,4),SAY("TCP_NODELAY"));v=65536;ck(!setsockopt(a,SOL_SOCKET,SO_KEEPALIVE,(char*)&v,4),SAY("SO_KEEPALIVE"));
 L=sizeof me;ck(!getpeername(a,(void*)&me,&L)&&me.sin_port==port&&L==16,SAY("getpeername"));L=sizeof me;ck(!getsockname(a,(void*)&me,&L)&&me.sin_port==h.sin_port&&L==16,SAY("getsockname"));
 ck(CreateIoCompletionPort((HANDLE)a,p,9,0)==p,SAY("the new socket on the port"));
 char rb[16];WSABUF b={16,rb};DWORD fl=0;OVERLAPPED ro={0};
 if(data)send(c,"again",5,0);r=!WSARecv(a,&b,1,0,&fl,&ro,0);ck(r||WSAGetLastError()==WSA_IO_PENDING,SAY("WSARecv"));q=0;g=GetQueuedCompletionStatus(p,&m,&k,&q,3000);ck(g&&q==&ro&&k==9&&m==5&&!memcmp(rb,data?"again":"hello",5),SAY("words arrive on the port"));
 ck(send(a,"yes",3,0)==3&&recv(c,rb,16,0)==3,SAY("an answer goes back"));
 memset(&ro,0,sizeof ro);b.len=16;fl=0;WSARecv(a,&b,1,0,&fl,&ro,0);closesocket(c);q=0;g=GetQueuedCompletionStatus(p,&m,&k,&q,3000);ck(g&&q==&ro&&m==0,SAY("the port tells of the end"));ck(!closesocket(a),SAY("closesocket"));
 if(event)CloseHandle(o.hEvent);}
int main(void){WSADATA d;WSAStartup(0x202,&d);l=mk();h.sin_family=AF_INET;h.sin_addr.s_addr=htonl(INADDR_LOOPBACK);bind(l,(void*)&h,sizeof h);int L=sizeof h;getsockname(l,(void*)&h,&L);listen(l,16);
 GUID g1=WSAID_ACCEPTEX,g2=WSAID_GETACCEPTEXSOCKADDRS;DWORD n;WSAIoctl(l,SIO_GET_EXTENSION_FUNCTION_POINTER,&g1,sizeof g1,&ax,sizeof ax,&n,0,0);WSAIoctl(l,SIO_GET_EXTENSION_FUNCTION_POINTER,&g2,sizeof g2,&ga,sizeof ga,&n,0,0);
 p=CreateIoCompletionPort((HANDLE)l,0,7,1);
 one(0,0,0,"plain");one(0,0,0,"plain again");one(64,0,0,"with words");one(0,1,0,"caller first");one(64,1,0,"caller first, with words");one(0,0,1,"with an event");
 char b[60];sprintf(b,"acceptex: %d wrong\n",bad);fputs(b,stdout);OutputDebugStringA(b);fflush(stdout);return bad;}
