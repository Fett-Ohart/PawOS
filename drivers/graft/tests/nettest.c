/* nettest <host> <port> <megabytes> [rounds]: sends pseudo-random data to an echo server and checks every byte that returns */
#include <winsock2.h>
#include <stdio.h>
#include <stdlib.h>
static unsigned seed_tx, seed_rx; static unsigned long long total;
static unsigned char next(unsigned *s){*s=*s*1664525u+1013904223u;return (unsigned char)(*s>>24);}
static SOCKET s;
static DWORD WINAPI tx(void*a){static unsigned char b[16384];unsigned long long left=total;while(left){int n=left>sizeof b?sizeof b:(int)left,i,o=0;for(i=0;i<n;i++)b[i]=next(&seed_tx);while(o<n){int r=send(s,(char*)b+o,n-o,0);if(r<=0){printf("send failed %d\n",WSAGetLastError());return 1;}o+=r;}left-=n;}return 0;}
int main(int c,char**v){WSADATA w;struct sockaddr_in a={0};int k,rounds=c>4?atoi(v[4]):1,bad=0;
WSAStartup(0x202,&w);a.sin_family=AF_INET;a.sin_addr.s_addr=inet_addr(v[1]);a.sin_port=htons(atoi(v[2]));total=(unsigned long long)atoi(v[3])<<20;
for(k=0;k<rounds;k++){static unsigned char b[16384];unsigned long long got=0;DWORD t=GetTickCount();HANDLE h;s=socket(AF_INET,SOCK_STREAM,0);
if(connect(s,(void*)&a,sizeof a)){printf("connect failed %d\n",WSAGetLastError());return 1;}
seed_tx=seed_rx=k+1;h=CreateThread(0,0,tx,0,0,0);
while(got<total){int i,n=recv(s,(char*)b,sizeof b,0);if(n<=0){printf("recv failed %d after %I64u\n",WSAGetLastError(),got);bad=1;break;}for(i=0;i<n;i++)if(b[i]!=next(&seed_rx)){printf("WRONG BYTE at %I64u\n",got+i);bad=1;break;}if(bad)break;got+=n;}
WaitForSingleObject(h,INFINITE);closesocket(s);t=GetTickCount()-t;if(bad)return 1;
printf("round %d: %I64u bytes out and back, all correct, %lu ms\n",k+1,got,t);fflush(stdout);}
printf("PASS\n");return 0;}
