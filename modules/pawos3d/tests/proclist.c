#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
int main(){DWORD f[]={2,4,6,15};for(int i=0;i<4;i++){SetLastError(0);HANDLE s=CreateToolhelp32Snapshot(f[i],0);printf("flags %lu: %p err %lu\n",f[i],s,GetLastError());
PROCESSENTRY32W w={sizeof w};PROCESSENTRY32 a={sizeof a};THREADENTRY32 t={sizeof t};SetLastError(0);int r=Process32FirstW(s,&w);printf(" W %d %lu %ls size %d\n",r,GetLastError(),w.szExeFile,(int)sizeof w);SetLastError(0);r=Process32First(s,&a);printf(" A %d %lu %s size %d\n",r,GetLastError(),a.szExeFile,(int)sizeof a);SetLastError(0);r=Thread32First(s,&t);printf(" T %d %lu\n",r,GetLastError());int n=0;while(Process32NextW(s,&w)){n++;if(n<4)printf(" next %ls\n",w.szExeFile);}printf(" n %d\n",n);}}
