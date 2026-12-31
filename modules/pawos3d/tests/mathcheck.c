/* mathcheck : the C99 math functions of ucrtbase against values from another C library. Prints how many are wrong.
 * GPL-2.0-or-later, Rune Paw. Values: mathcheck.h */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "mathcheck.h"
static double d(unsigned long long b){double x;memcpy(&x,&b,8);return x;}
int main(void){HMODULE u=LoadLibraryA("ucrtbase.dll");char f[20];int bad=0,n=0;
 for(unsigned i=0;i<sizeof D/sizeof*D;i++){double(__cdecl*p)(double)=(void*)GetProcAddress(u,D[i].n);float(__cdecl*q)(float);double x=d(D[i].x),w=d(D[i].y),g;
  if(!p){printf("no %s\n",D[i].n);bad++;continue;}g=p(x);n++;
  if(!(w!=w?g!=g:g==w||(w<1e-300&&w>-1e-300&&g-w<1e-315&&w-g<1e-315)||(g-w<=w*1e-14&&w-g<=w*1e-14)||(w<0&&g-w<=-w*1e-14&&w-g<=-w*1e-14))){printf("%s(%.17g) = %.17g, wanted %.17g\n",D[i].n,x,g,w);bad++;}
  sprintf(f,"%sf",D[i].n);q=(void*)GetProcAddress(u,f);if(!q){printf("no %s\n",f);bad++;continue;}
  if((float)x==x&&w==w&&(w>1e-30||w<-1e-30)&&w<1e30&&w>-1e30){double e;g=q((float)x);n++;e=g/w-1;if(e>1e-6||e<-1e-6){printf("%s(%.9g) = %.9g, wanted %.9g\n",f,x,g,w);bad++;}}}
 for(unsigned i=0;i<sizeof L/sizeof*L;i++){void*p=(void*)GetProcAddress(u,L[i].n);long long g;if(!p){printf("no %s\n",L[i].n);bad++;continue;}n++;
  g=L[i].n[1]=='l'?((long long(__cdecl*)(double))p)(d(L[i].x)):((long(__cdecl*)(double))p)(d(L[i].x));if(g!=L[i].y){printf("%s(%.17g) = %lld, wanted %lld\n",L[i].n,d(L[i].x),g,L[i].y);bad++;}}
 {int(__cdecl*gr)(void)=(void*)GetProcAddress(u,"fegetround"),(__cdecl*sr)(int)=(void*)GetProcAddress(u,"fesetround"),(__cdecl*ce)(int)=(void*)GetProcAddress(u,"feclearexcept"),(__cdecl*te)(int)=(void*)GetProcAddress(u,"fetestexcept");
  double(__cdecl*ri)(double)=(void*)GetProcAddress(u,"rint");volatile double z=0,r;
  if(gr()!=0)bad++,printf("rounding isn't nearest\n");sr(0x200);if(gr()!=0x200||ri(1.25)!=2)bad++,printf("can't round up\n");sr(0);
  ce(31);r=1/z;(void)r;if(te(31)!=8)bad++,printf("divide by zero isn't noted: %x\n",te(31));r=ri(1.25);if(te(31)!=9)bad++,printf("inexact isn't noted: %x\n",te(31));ce(8);if(te(31)!=1)bad++,printf("can't clear one flag: %x\n",te(31));n+=5;}
 {double(__cdecl*q)(double,double,int*)=(void*)GetProcAddress(u,"remquo"),(__cdecl*na)(const char*)=(void*)GetProcAddress(u,"nan");int k=0;double r=q(29,3,&k);if(r!=-1||(k&7)!=2)bad++,printf("remquo %g %d\n",r,k);if(na("")==na(""))bad++,printf("nan is a number\n");n+=2;}
 printf("%d checks, %d wrong\n",n,bad);return bad;}
