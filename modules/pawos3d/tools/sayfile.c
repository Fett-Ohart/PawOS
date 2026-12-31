/* sayfile FILES... : copies text files into the kernel debug log, line by line, each marked with the file's name. GPL-2.0-or-later, Rune Paw. */
#include <windows.h>
#include <stdio.h>
int main(int c,char**v){char b[500],o[700];for(int i=1;i<c;i++){WIN32_FIND_DATAA f;HANDLE h=FindFirstFileA(v[i],&f);if(h==INVALID_HANDLE_VALUE)continue;do{char p[600];strcpy(p,v[i]);char*s=strrchr(p,'\\');strcpy(s?s+1:p,f.cFileName);
 HANDLE x=CreateFileA(p,GENERIC_READ,7,0,OPEN_EXISTING,0,0);if(x==INVALID_HANDLE_VALUE)continue;int n=0;DWORD r;char ch;static char buf[1<<20];r=0;LARGE_INTEGER z;GetFileSizeEx(x,&z);if(z.QuadPart>20000)SetFilePointer(x,-20000,0,FILE_END);ReadFile(x,buf,sizeof buf,&r,0);CloseHandle(x);
 for(DWORD k=0;k<=r;k++){ch=k<r?buf[k]:'\n';if(ch=='\n'||n>400){b[n]=0;if(n){sprintf(o,"@@%s: %s\n",f.cFileName,b);OutputDebugStringA(o);}n=0;}else if(ch!='\r')b[n++]=ch;}}while(FindNextFileA(h,&f));}return 0;}
