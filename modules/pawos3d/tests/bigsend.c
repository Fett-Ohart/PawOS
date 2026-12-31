/* Big answers from a server the way modern programs send them: overlapped sends of any size, in one
 * or several pieces, reported to a completion port, to a reader that is quick or slow.
 * Every byte has to arrive once and in order, and every send has to report its whole length.
 * Part of PawOS, GPL-2.0-or-later. */
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
static int bad;
static void say(int ok,const char*w,const char*m,long long v){char b[200];if(ok)return;bad++;snprintf(b,sizeof b,"WRONG %s: %s (%lld)\n",w,m,v);printf("%s",b);fflush(stdout);OutputDebugStringA(b);}
typedef struct{SOCKET s;long long want,got,firstbad;int slow;}R;
static unsigned char at(long long i){return (unsigned char)(i*31+(i>>8)*7+(i>>16));}
static DWORD WINAPI reader(void*p){R*r=p;static __thread char b[9000];if(r->slow)Sleep(r->slow);while(r->got<r->want){int n=recv(r->s,b,r->slow?1500:sizeof b,0);if(n<=0)break;for(int i=0;i<n;i++)if((unsigned char)b[i]!=at(r->got+i)&&r->firstbad<0)r->firstbad=r->got+i;r->got+=n;}return 0;}
static void pair(SOCKET*a,SOCKET*b){SOCKET l=socket(AF_INET,SOCK_STREAM,0);struct sockaddr_in x={AF_INET};int n=sizeof x;x.sin_addr.s_addr=htonl(INADDR_LOOPBACK);bind(l,(void*)&x,sizeof x);getsockname(l,(void*)&x,&n);listen(l,1);*a=WSASocketW(AF_INET,SOCK_STREAM,0,0,0,WSA_FLAG_OVERLAPPED);connect(*a,(void*)&x,sizeof x);*b=accept(l,0,0);closesocket(l);}
/* COUNT sends of SIZE bytes, each cut into PIECES, all handed over at once */
static void run(const char*w,int size,int pieces,int count,int slow,int nonblock,int reading){
    SOCKET a,b;pair(&a,&b);HANDLE port=CreateIoCompletionPort((HANDLE)b,0,7,0);u_long one=1;if(nonblock)ioctlsocket(b,FIONBIO,&one);
    long long all=(long long)size*count;char*d=malloc(all);for(long long i=0;i<all;i++)d[i]=at(i);
    /* a server normally has a receive waiting on the same socket all the time */
    OVERLAPPED ro;memset(&ro,0,sizeof ro);char rb[100];WSABUF rw={sizeof rb,rb};DWORD fl=0,n=0;if(reading)WSARecv(b,&rw,1,&n,&fl,&ro,0);
    R r={a,all,0,-1,slow};HANDLE t=CreateThread(0,0,reader,&r,0,0);
    OVERLAPPED*o=calloc(count,sizeof*o);WSABUF v[8];int waiting=0;
    for(int c=0;c<count;c++){char*p=d+(long long)c*size;int left=size;for(int i=0;i<pieces;i++){int k=i==pieces-1?left:i==0&&pieces>1?4:size/pieces;if(k>left)k=left;v[i].buf=p;v[i].len=k;p+=k;left-=k;}
        int e=WSASend(b,v,pieces,&n,0,&o[c],0);if(e&&WSAGetLastError()!=WSA_IO_PENDING)say(0,w,"send refused",WSAGetLastError());else waiting++;}
    while(waiting){ULONG_PTR key;OVERLAPPED*x=0;n=0;BOOL ok=GetQueuedCompletionStatus(port,&n,&key,&x,5000);if(!x){say(0,w,"sends that never reported",waiting);break;}say(ok,w,"send failed",GetLastError());say(n==(DWORD)size,w,"a send reported another length",n);waiting--;}
    if(WaitForSingleObject(t,5000))say(0,w,"bytes that arrived before it got stuck",r.got);
    say(r.got==all,w,"bytes arrived",r.got);say(r.firstbad<0,w,"first wrong byte",r.firstbad);
    closesocket(a);closesocket(b);WaitForSingleObject(t,3000);}
int main(void){WSADATA w;WSAStartup(0x202,&w);
    run("small",20,1,1,0,0,1);run("two pieces",3000,2,1,0,0,1);run("8 KB",8192,1,1,0,0,1);run("20 KB",20000,1,1,0,0,1);run("20 KB in 3",20000,3,1,0,0,1);
    run("70 KB",70000,1,1,0,0,1);run("70 KB in 2",70000,2,1,0,0,1);run("300 KB",300000,1,1,0,0,1);run("300 KB, slow reader",300000,2,1,300,0,1);
    run("1 MB, not blocking",1000000,1,1,0,1,1);run("70 KB, not blocking, slow",70000,2,1,300,1,1);run("five times 30 KB",30000,2,5,0,1,1);run("five times 30 KB, slow",30000,2,5,300,1,1);
    run("1 MB, no receive waiting",1000000,1,1,0,0,0);
    char b[60];sprintf(b,"bigsend: %d wrong\n",bad);printf("%s",b);OutputDebugStringA(b);return bad!=0;}
