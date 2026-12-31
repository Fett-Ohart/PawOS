/* onoff <times>: switches every Intel PRO/100 (VEN_8086, network class) card off and on again */
#include <initguid.h>
#include <windows.h>
#include <setupapi.h>
#include <stdio.h>
static const GUID NETC={0x4D36E972,0xE325,0x11CE,{0xBF,0xC1,0x08,0x00,0x2B,0xE1,0x03,0x18}};
static int set(HDEVINFO h,SP_DEVINFO_DATA*d,DWORD st){SP_PROPCHANGE_PARAMS p={0};p.ClassInstallHeader.cbSize=sizeof(SP_CLASSINSTALL_HEADER);p.ClassInstallHeader.InstallFunction=DIF_PROPERTYCHANGE;p.StateChange=st;p.Scope=DICS_FLAG_CONFIGSPECIFIC;
if(!SetupDiSetClassInstallParamsW(h,d,&p.ClassInstallHeader,sizeof p)||!SetupDiCallClassInstaller(DIF_PROPERTYCHANGE,h,d)){printf("failed %lu\n",GetLastError());return 0;}return 1;}
int main(int c,char**v){int n=c>1?atoi(v[1]):1,i,k;HDEVINFO h=SetupDiGetClassDevsA(&NETC,"PCI",0,DIGCF_PRESENT);SP_DEVINFO_DATA d={sizeof d};
for(k=0;SetupDiEnumDeviceInfo(h,k,&d);k++){char id[200]="";SetupDiGetDeviceRegistryPropertyA(h,&d,SPDRP_HARDWAREID,0,(BYTE*)id,sizeof id,0);printf("%s\n",id);if(c>2&&!strstr(id,v[2]))continue;
for(i=0;i<n;i++){int a=set(h,&d,DICS_DISABLE);Sleep(1500);int b=set(h,&d,DICS_ENABLE);printf("round %d: off %d, on %d\n",i+1,a,b);fflush(stdout);Sleep(3000);}}
return 0;}
