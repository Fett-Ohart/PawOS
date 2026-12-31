/* What a program is told about the PC's own network: addresses, router, name server, best route,
 * change notices, "are we online?". Part of PawOS, GPL-2.0-or-later. */
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <initguid.h>
#include <netlistmgr.h>
#include <stdio.h>
DEFINE_GUID(kNLM,0xDCB00C01,0x570F,0x4A9B,0x8D,0x69,0x19,0x9F,0xDB,0xA5,0x72,0x3B);DEFINE_GUID(kINLM,0xDCB00000,0x570F,0x4A9B,0x8D,0x69,0x19,0x9F,0xDB,0xA5,0x72,0x3B);
static int bad;static char l[600];
static void out(const char*s){printf("%s\n",s);fflush(stdout);OutputDebugStringA(s);OutputDebugStringA("\n");}
#define SAY(...) (snprintf(l,sizeof l,"net " __VA_ARGS__),out(l))
static void ok(int c,const char*w,long long v){if(!c){bad++;SAY("WRONG %s (%lld)",w,v);}}
static const char*ip(SOCKET_ADDRESS*a){static char b[4][60];static int n;char*r=b[n++&3];struct sockaddr_in*s=(void*)a->lpSockaddr;unsigned char*p;if(!s)return "none";p=(void*)&s->sin_addr;snprintf(r,60,"%u.%u.%u.%u:%u fam %u len %d",p[0],p[1],p[2],p[3],ntohs(s->sin_port),s->sin_family,a->iSockaddrLength);return r;}
int main(void){WSADATA w;WSAStartup(0x202,&w);ULONG n=0,r;
    ULONG fl=GAA_FLAG_INCLUDE_PREFIX|GAA_FLAG_INCLUDE_GATEWAYS;r=GetAdaptersAddresses(AF_UNSPEC,fl,0,0,&n);ok(r==ERROR_BUFFER_OVERFLOW&&n,"first call asks for room",r);
    IP_ADAPTER_ADDRESSES*a=malloc(n+8);memset((char*)a+n,0x5a,8);ULONG m=n;r=GetAdaptersAddresses(AF_UNSPEC,fl,0,a,&m);ok(!r,"GetAdaptersAddresses",r);
    for(int i=0;i<8;i++)ok(((unsigned char*)a)[n+i]==0x5a,"wrote past the room it asked for",i);
    int up=0;if(!r)for(IP_ADAPTER_ADDRESSES*x=a;x;x=x->Next){SAY("adapter %s if %lu type %lu status %d mtu %lu flags %lx len %lu mac %lu speed %llu conn %d luid %llx",x->AdapterName,x->IfIndex,x->IfType,x->OperStatus,x->Mtu,x->Flags,x->Length,x->PhysicalAddressLength,x->TransmitLinkSpeed,x->ConnectionType,(unsigned long long)x->Luid.Value);
        SAY("  name \"%ls\" about \"%ls\" suffix \"%ls\"",x->FriendlyName?x->FriendlyName:L"NULL",x->Description?x->Description:L"NULL",x->DnsSuffix?x->DnsSuffix:L"NULL");
        for(IP_ADAPTER_UNICAST_ADDRESS*u=x->FirstUnicastAddress;u;u=u->Next){SAY("  address %s /%u dad %d prefix %d suffix %d",ip(&u->Address),u->OnLinkPrefixLength,u->DadState,u->PrefixOrigin,u->SuffixOrigin);
            ok(u->Address.lpSockaddr->sa_family!=AF_INET||(!((struct sockaddr_in*)u->Address.lpSockaddr)->sin_port&&u->Address.iSockaddrLength==16),"shape of an address",u->Address.iSockaddrLength);}
        for(IP_ADAPTER_GATEWAY_ADDRESS*g=x->FirstGatewayAddress;g;g=g->Next)SAY("  router %s",ip(&g->Address));
        for(IP_ADAPTER_DNS_SERVER_ADDRESS*d=x->FirstDnsServerAddress;d;d=d->Next)SAY("  names from %s",ip(&d->Address));
        if(x->IfType!=IF_TYPE_SOFTWARE_LOOPBACK&&x->OperStatus==IfOperStatusUp){up++;ok(!x->FirstUnicastAddress||x->FirstUnicastAddress->OnLinkPrefixLength,"size of the network",0);ok(x->FirstUnicastAddress!=0,"real card has an address",0);ok(x->FirstGatewayAddress!=0,"real card has a router",0);ok(x->FirstDnsServerAddress!=0,"real card has a name server",0);ok(x->FriendlyName&&x->FriendlyName[0],"real card has a name",0);ok(x->Description&&x->Description[0],"real card has a description",0);ok(x->PhysicalAddressLength==6,"hardware address",x->PhysicalAddressLength);}}
    ok(up>0,"a card that is up",up);
    DWORD best=0;r=GetBestInterface(inet_addr("8.8.8.8"),&best);ok(!r&&best,"GetBestInterface",r);SAY("best interface %lu",best);
    MIB_IPFORWARDROW row;memset(&row,0,sizeof row);r=GetBestRoute(inet_addr("8.8.8.8"),0,&row);ok(!r&&row.dwForwardNextHop,"GetBestRoute",r);
    struct sockaddr_in t2={AF_INET};t2.sin_addr.s_addr=inet_addr("8.8.8.8");SOCKET s=socket(AF_INET,SOCK_DGRAM,0);struct sockaddr_in t={AF_INET,htons(53)};t.sin_addr.s_addr=inet_addr("8.8.8.8");int k=sizeof t;r=connect(s,(void*)&t,k);ok(!r,"connect without sending",WSAGetLastError());memset(&t,0,sizeof t);k=sizeof t;getsockname(s,(void*)&t,&k);SAY("own address by connect %s",inet_ntoa(t.sin_addr));ok(t.sin_addr.s_addr&&t.sin_addr.s_addr!=htonl(INADDR_LOOPBACK),"own address by connect",0);
    SOCKET_ADDRESS_LIST*al;static char lb[4000];DWORD got=0;SOCKET s2=socket(AF_INET,SOCK_DGRAM,0);r=WSAIoctl(s2,SIO_ADDRESS_LIST_QUERY,0,0,lb,sizeof lb,&got,0,0);ok(!r,"SIO_ADDRESS_LIST_QUERY",WSAGetLastError());al=(void*)lb;if(!r)SAY("address list %d, first %s",al->iAddressCount,al->iAddressCount?ip(&al->Address[0]):"-");
    u_long one=1;ioctlsocket(s2,FIONBIO,&one);struct sockaddr_in via={0};r=WSAIoctl(s2,SIO_ROUTING_INTERFACE_QUERY,&t2,sizeof t2,&via,sizeof via,&got,0,0);ok(!r&&via.sin_addr.s_addr==t.sin_addr.s_addr,"SIO_ROUTING_INTERFACE_QUERY",WSAGetLastError());r=WSAIoctl(s2,SIO_ADDRESS_LIST_CHANGE,0,0,0,0,&got,0,0);SAY("SIO_ADDRESS_LIST_CHANGE: %ld %d (Windows: -1 10035)",r,WSAGetLastError());
    OVERLAPPED o;memset(&o,0,sizeof o);o.hEvent=CreateEventA(0,1,0,0);HANDLE h=0;r=NotifyAddrChange(&h,&o);ok(r==ERROR_IO_PENDING,"NotifyAddrChange",r);ok(WaitForSingleObject(o.hEvent,200)==WAIT_TIMEOUT,"no change means no notice",0);
    WSAQUERYSETW q;memset(&q,0,sizeof q);q.dwSize=sizeof q;q.dwNameSpace=NS_NLA;HANDLE lk=0;r=WSALookupServiceBeginW(&q,LUP_RETURN_ALL|LUP_CONTAINERS,&lk);SAY("NLA lookup: %ld error %d (Windows: 0 0)",r,r?WSAGetLastError():0);
    INetworkListManager*nl=0;CoInitialize(0);HRESULT hr=CoCreateInstance(&kNLM,0,CLSCTX_ALL,&kINLM,(void**)&nl);ok(hr==S_OK,"network list manager",hr);if(nl){NLM_CONNECTIVITY c=0;VARIANT_BOOL b=0;hr=INetworkListManager_GetConnectivity(nl,&c);SAY("connectivity %lx %x",hr,c);ok(c&0x40,"online by IPv4",c);hr=nl->lpVtbl->IsConnectedToInternet(nl,&b);ok(b,"IsConnectedToInternet",hr);}
    SAY("netadapt: %d wrong",bad);return bad!=0;}
