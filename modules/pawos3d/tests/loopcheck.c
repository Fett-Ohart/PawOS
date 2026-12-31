/* loopcheck : one program talks to itself over 127.0.0.1, and every question about that connection gets the right answer. GPL-2.0-or-later, Rune Paw */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <mswsock.h>
#include <stdio.h>
static struct sockaddr_storage A;static int L;static int bad;void show(void);static void ck(int ok,const char*t){char b[240];sprintf(b,"%-6s%s (error %d)\n",ok?"ok":"WRONG",t,ok?0:WSAGetLastError());printf("%s",b);OutputDebugStringA(b);bad+=!ok;if(!ok&&(strstr(t,"name")||strstr(t,"accept"))){show();}WSASetLastError(0);}
void show(void){struct sockaddr_in*a=(void*)&A;char b[120];sprintf(b,"       it said: family %d, %s, port %d, length %d\n",a->sin_family,inet_ntoa(a->sin_addr),ntohs(a->sin_port),L);printf("%s",b);OutputDebugStringA(b);}
static int is(int port){struct sockaddr_in*a=(void*)&A;return L==16&&a->sin_family==AF_INET&&a->sin_addr.s_addr==htonl(INADDR_LOOPBACK)&&ntohs(a->sin_port)==port;}
#define CLR (memset(&A,0xEE,sizeof A),L=sizeof A)
static void opts(SOCKET s,const char*w){char t[120];int v,l;struct{int lv,o;const char*n;int val;}O[]={{IPPROTO_TCP,TCP_NODELAY,"TCP_NODELAY",1},{SOL_SOCKET,SO_KEEPALIVE,"SO_KEEPALIVE",1},{SOL_SOCKET,SO_SNDBUF,"SO_SNDBUF",65536},{SOL_SOCKET,SO_RCVBUF,"SO_RCVBUF",65536},{SOL_SOCKET,SO_REUSEADDR,"SO_REUSEADDR",1},{SOL_SOCKET,SO_DONTLINGER,"SO_DONTLINGER",1},{SOL_SOCKET,SO_OOBINLINE,"SO_OOBINLINE",1},{SOL_SOCKET,SO_SNDTIMEO,"SO_SNDTIMEO",5000},{SOL_SOCKET,SO_RCVTIMEO,"SO_RCVTIMEO",5000},{IPPROTO_IP,IP_TOS,"IP_TOS",0},{IPPROTO_IP,IP_TTL,"IP_TTL",64}};
 for(unsigned i=0;i<sizeof O/sizeof*O;i++){v=O[i].val;sprintf(t,"%s: set %s",w,O[i].n);ck(!setsockopt(s,O[i].lv,O[i].o,(char*)&v,4),t);v=0;l=4;sprintf(t,"%s: get %s",w,O[i].n);ck(!getsockopt(s,O[i].lv,O[i].o,(char*)&v,&l),t);}
 struct linger g={1,2};sprintf(t,"%s: set SO_LINGER",w);ck(!setsockopt(s,SOL_SOCKET,SO_LINGER,(char*)&g,sizeof g),t);v=0;l=4;sprintf(t,"%s: SO_ERROR is 0",w);ck(!getsockopt(s,SOL_SOCKET,SO_ERROR,(char*)&v,&l)&&!v,t);
 v=0;l=4;sprintf(t,"%s: SO_TYPE is stream",w);ck(!getsockopt(s,SOL_SOCKET,SO_TYPE,(char*)&v,&l)&&v==SOCK_STREAM,t);u_long n=1;sprintf(t,"%s: FIONBIO",w);ck(!ioctlsocket(s,FIONBIO,&n),t);n=9;sprintf(t,"%s: FIONREAD",w);ck(!ioctlsocket(s,FIONREAD,&n)&&!n,t);
 struct tcp_keepalive k={1,30000,1000};DWORD r=0;sprintf(t,"%s: SIO_KEEPALIVE_VALS",w);ck(!WSAIoctl(s,SIO_KEEPALIVE_VALS,&k,sizeof k,0,0,&r,0,0),t);}
static void names(SOCKET s,const char*w,int me,int you){char t[120];CLR;sprintf(t,"%s: getsockname",w);ck(!getsockname(s,(void*)&A,&L)&&is(me),t);CLR;sprintf(t,"%s: getpeername",w);ck(!getpeername(s,(void*)&A,&L)&&is(you),t);}
int main(){WSADATA d;WSAStartup(0x202,&d);SOCKET l=socket(AF_INET,SOCK_STREAM,0),c,a;struct sockaddr_in h={AF_INET};h.sin_addr.s_addr=htonl(INADDR_LOOPBACK);u_long n=1;ck(!bind(l,(void*)&h,sizeof h),"bind");
 CLR;ck(!getsockname(l,(void*)&A,&L)&&L==16,"listener: getsockname");int sp=ntohs(((struct sockaddr_in*)&A)->sin_port),cp;h.sin_port=htons(sp);ck(!listen(l,8),"listen");ioctlsocket(l,FIONBIO,&n);
 CLR;{SOCKET q=accept(l,(void*)&A,&L);int e=WSAGetLastError();char m[90];sprintf(m,"  accept gave %d, error %d\n",(int)q,e);printf("%s",m);OutputDebugStringA(m);WSASetLastError(e);bad+=0;ck(q==INVALID_SOCKET&&e==WSAEWOULDBLOCK,"accept with nobody there says WSAEWOULDBLOCK");}
 for(int k=0;k<3;k++){char w[40];c=socket(AF_INET,SOCK_STREAM,0);ck(!connect(c,(void*)&h,sizeof h),"connect");L=sizeof A;getsockname(c,(void*)&A,&L);cp=ntohs(((struct sockaddr_in*)&A)->sin_port);{char q[60];sprintf(q,"  client port %d, listener port %d\n",cp,sp);printf("%s",q);OutputDebugStringA(q);}Sleep(50);CLR;
  a=k==0?accept(l,(void*)&A,&L):k==1?WSAAccept(l,(void*)&A,&L,0,0):accept(l,0,0);sprintf(w,"accepted %d",k);ck(a!=INVALID_SOCKET&&(k==2||is(cp)),w);names(a,w,sp,cp);names(c,"client",cp,sp);if(!k||k==2)opts(a,w);if(!k)opts(c,"client");names(a,w,sp,cp);
  char b[8]={0};ck(send(c,"hello",5,0)==5,"send");Sleep(50);n=0;ck(!ioctlsocket(a,FIONREAD,&n)&&n==5,"FIONREAD is 5");CLR;int g=recvfrom(a,b,2,0,(void*)&A,&L);ck(g==2&&!memcmp(b,"he",2),"recvfrom on a stream");char t[160];sprintf(t,"  (it left family %x, length %d)\n",A.ss_family,L);printf("%s",t);OutputDebugStringA(t);
  WSABUF wb={5,b};DWORD r=0,f=0;ck(!WSARecv(a,&wb,1,&r,&f,0,0)&&r==3,"WSARecv the rest");ck(sendto(a,"yes",3,0,0,0)==3,"sendto without a name");ck(sendto(a,"no!",3,0,(void*)&h,sizeof h)==3,"sendto with a name on a stream");Sleep(50);u_long z=0;ioctlsocket(c,FIONBIO,&z);{int got=0,x;while(got<6&&(x=recv(c,b,8,0))>0)got+=x;ck(got==6,"both arrive");}
  ck(!shutdown(c,SD_SEND),"shutdown");Sleep(50);ck(recv(a,b,8,0)==0,"the other side sees the end");names(a,"after the end",sp,cp);closesocket(c);closesocket(a);}
 char b[60];sprintf(b,"loopcheck: %d wrong\n",bad);printf("%s",b);OutputDebugStringA(b);ExitProcess(bad);}
