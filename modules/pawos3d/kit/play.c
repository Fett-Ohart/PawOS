/* play.c : the GameKit's step 2. Lists the installed Steam games, puts the 3D parts next to the chosen one and starts it.
   play.exe [GAME.EXE] plays, play.exe /undo [GAME.EXE] takes the parts out again. GPL-2.0-or-later, Rune Paw.
   Build: x86_64-w64-mingw32-gcc -O2 -s -static play.c -o play.exe */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#define KIT "C:\\GameKit\\"
#define LIST "GameKit-files.txt" /* what we put next to a game */
#define MAXG 200
static struct game{char name[128],dir[MAX_PATH];int id;}g[MAXG];static int games;
static struct prog{char path[MAX_PATH];unsigned size;int minus;}p[MAXG];static int progs;
static FILE*logf_;
static void both(const char*f,...){va_list a;va_start(a,f);vprintf(f,a);va_end(a);fflush(stdout);if(logf_){va_start(a,f);vfprintf(logf_,f,a);va_end(a);fflush(logf_);}}
static int there(const char*f){return GetFileAttributesA(f)!=INVALID_FILE_ATTRIBUTES;}
static char*load(const char*f,unsigned max,unsigned*size){FILE*h=fopen(f,"rb");if(!h)return 0;fseek(h,0,SEEK_END);long n=ftell(h);rewind(h);if(n<0||(unsigned long)n>max)n=max;
 char*b=malloc(n+1);if(b){n=fread(b,1,n,h);b[n]=0;*size=n;}fclose(h);return b;}
static char*low(char*s){for(char*c=s;*c;c++)*c=tolower((unsigned char)*c);return s;}
/* "key"   "value" in Valve's text files; returns where to go on */
static char*value(char*t,const char*key,char*out,int n){char k[64];snprintf(k,sizeof k,"\"%s\"",key);char*q=strstr(t,k);if(!q)return 0;q+=strlen(k);while(*q==' '||*q=='\t')q++;if(*q++!='"')return 0;
 int i=0;while(*q&&*q!='"'){if(*q=='\\'&&q[1])q++;if(i<n-1)out[i++]=*q;q++;}out[i]=0;return q;}
static void library(const char*root){char f[MAX_PATH+40];snprintf(f,sizeof f,"%s\\steamapps\\appmanifest_*.acf",root);WIN32_FIND_DATAA d;HANDLE h=FindFirstFileA(f,&d);if(h==INVALID_HANDLE_VALUE)return;
 do{char m[MAX_PATH*2],id[32],dir[160];unsigned n;snprintf(m,sizeof m,"%s\\steamapps\\%s",root,d.cFileName);char*t=load(m,1<<20,&n);if(!t)continue;struct game*x=&g[games];
  if(games<MAXG&&value(t,"appid",id,sizeof id)&&value(t,"name",x->name,sizeof x->name)&&value(t,"installdir",dir,sizeof dir)){x->id=atoi(id);snprintf(x->dir,MAX_PATH,"%s\\steamapps\\common\\%s",root,dir);
   int known=x->id==228980||!there(x->dir);for(int i=0;i<games;i++)if(g[i].id==x->id)known=1;if(!known)games++;}
  free(t);}while(FindNextFileA(h,&d));FindClose(h);}
static void steam(const char*root){if(!*root||!there(root))return;library(root);char f[MAX_PATH+40],path[MAX_PATH];unsigned n;snprintf(f,sizeof f,"%s\\steamapps\\libraryfolders.vdf",root);char*t=load(f,1<<20,&n),*q=t;
 while(q&&(q=value(q,"path",path,sizeof path)))library(path);free(t);}
static void find(void){char r[MAX_PATH];DWORD n;
 static const struct{HKEY k;const char*s,*v;}w[]={{HKEY_CURRENT_USER,"Software\\Valve\\Steam","SteamPath"},{HKEY_LOCAL_MACHINE,"SOFTWARE\\WOW6432Node\\Valve\\Steam","InstallPath"},{HKEY_LOCAL_MACHINE,"SOFTWARE\\Valve\\Steam","InstallPath"}};
 for(int i=0;i<3;i++){HKEY k;if(RegOpenKeyExA(w[i].k,w[i].s,0,KEY_READ,&k))continue;n=sizeof r-1;memset(r,0,sizeof r);if(!RegQueryValueExA(k,w[i].v,0,0,(BYTE*)r,&n)){for(char*c=r;*c;c++)if(*c=='/')*c='\\';steam(r);}RegCloseKey(k);}
 static const char*const d[]={"Program Files (x86)\\Steam","Program Files\\Steam","Steam","SteamLibrary","Games\\Steam"};
 for(char c='C';c<='Z';c++){snprintf(r,sizeof r,"%c:\\",c);UINT t=GetDriveTypeA(r);if(t!=DRIVE_FIXED&&t!=DRIVE_REMOVABLE)continue;for(int i=0;i<5;i++){snprintf(r,sizeof r,"%c:\\%s",c,d[i]);steam(r);}}}
/* programs in a game's folder; helpers and installers go to the end of the list */
static void search(const char*dir,int deep){char f[MAX_PATH*2];snprintf(f,sizeof f,"%s\\*",dir);WIN32_FIND_DATAA d;HANDLE h=FindFirstFileA(f,&d);if(h==INVALID_HANDLE_VALUE)return;
 do{if(d.cFileName[0]=='.')continue;snprintf(f,sizeof f,"%s\\%s",dir,d.cFileName);if(strlen(f)>=MAX_PATH)continue;if(d.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY){if(deep<6)search(f,deep+1);continue;}
  size_t l=strlen(f);if(l<4||_stricmp(f+l-4,".exe")||progs>=MAXG)continue;struct prog*x=&p[progs++];strcpy(x->path,f);x->size=d.nFileSizeLow;x->minus=0;char n[MAX_PATH*2];strcpy(n,f+strlen(dir)-0);low(n);
  static const char*const bad[]={"unins","crash","redist","setup","vc_","dxweb","dotnet","helper","report","prereq","install","touchup","cleanup","server","editor","tool","config","launcher"};
  char whole[MAX_PATH*2];strcpy(whole,f);low(whole);if(strstr(whole,"redist"))x->minus=1;for(unsigned i=0;i<sizeof bad/sizeof*bad;i++)if(strstr(n,bad[i]))x->minus=1;}while(FindNextFileA(h,&d));FindClose(h);}
static int cmp(const void*a,const void*b){const struct prog*x=a,*y=b;if(x->minus!=y->minus)return x->minus-y->minus;return x->size<y->size?1:x->size>y->size?-1:0;}
static int ask(const char*q,int n){char l[32];for(;;){both("%s (1 to %d): ",q,n);if(!fgets(l,sizeof l,stdin))return -1;int i=atoi(l);if(l[0]=='\n'||l[0]=='\r')i=1;if(i>=1&&i<=n)return i-1;}}
static int bits(const char*f){unsigned n;char*b=load(f,4096,&n);int r=0;if(b&&n>256&&b[0]=='M'&&b[1]=='Z'){unsigned o=*(unsigned*)(b+0x3c);if(o+6<n){unsigned short m=*(unsigned short*)(b+o+4);r=m==0x8664?64:m==0x14c?32:-1;}}free(b);return r;}
/* which 3D doors a file mentions, for the log */
static void doors(const char*f,char*out){static const char*const w[]={"d3d12.dll","d3d11.dll","d3d10.dll","d3d9.dll","ddraw.dll","opengl32.dll","vulkan-1.dll","sdl2.dll","sdl3.dll","unityplayer.dll","mscoree.dll","xinput1_4.dll","mf.dll"};
 unsigned n;char*b=load(f,200u<<20,&n);*out=0;if(!b)return;for(unsigned i=0;i<sizeof w/sizeof*w;i++){unsigned l=strlen(w[i]);char big=(char)toupper(w[i][0]);for(unsigned a=0;a+2*l<n;a++){if(b[a]!=w[i][0]&&b[a]!=big)continue;unsigned c=0;while(c<l&&tolower((unsigned char)b[a+c])==w[i][c])c++;
   if(c<l){c=0;while(c<l&&!b[a+2*c+1]&&tolower((unsigned char)b[a+2*c])==w[i][c])c++;}if(c==l){strcat(out," ");strcat(out,w[i]);break;}}}free(b);}
static int small;/* a 32-bit game */
static int place(const char*from,const char*dir,int onlymissing,FILE*list){char f[MAX_PATH*2],t[MAX_PATH*2],s[MAX_PATH*2];int n=0;snprintf(f,sizeof f,"%s*.dll",from);WIN32_FIND_DATAA d;HANDLE h=FindFirstFileA(f,&d);if(h==INVALID_HANDLE_VALUE)return 0;
 do{snprintf(t,sizeof t,"%s\\%s",dir,d.cFileName);if(there(t))continue;if(onlymissing){if(!small||!GetSystemWow64DirectoryA(s,MAX_PATH))GetSystemDirectoryA(s,MAX_PATH);strcat(s,"\\");strcat(s,d.cFileName);if(there(s))continue;}
  snprintf(s,sizeof s,"%s%s",from,d.cFileName);if(CopyFileA(s,t,TRUE)){n++;if(list)fprintf(list,"%s\n",d.cFileName);}else both("  %s could not be copied (error %lu). Is the drive full?\n",d.cFileName,GetLastError());}while(FindNextFileA(h,&d));FindClose(h);return n;}
static int undo(const char*dir){char f[MAX_PATH*2],l[MAX_PATH],t[MAX_PATH*3];snprintf(f,sizeof f,"%s\\"LIST,dir);FILE*h=fopen(f,"r");if(!h)return 0;int n=0;
 while(fgets(l,sizeof l,h)){l[strcspn(l,"\r\n")]=0;if(!*l||strpbrk(l,"\\/:"))continue;snprintf(t,sizeof t,"%s\\%s",dir,l);if(DeleteFileA(t))n++;}fclose(h);DeleteFileA(f);return n;}
int main(int c,char**v){int back=c>1&&!strcmp(v[1],"/undo"),id=0;char exe[MAX_PATH]="",dir[MAX_PATH],f[MAX_PATH*2],d[400];logf_=fopen(KIT"logs\\play.txt","a");SYSTEMTIME t;GetLocalTime(&t);
 if(logf_)fprintf(logf_,"\n---- %04d-%02d-%02d %02d:%02d\n",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute);
 find();
 if(back&&c>2){if(!GetFullPathNameA(v[2],MAX_PATH,dir,0)||!there(dir)){both("I can't find %s\n",v[2]);return 1;}*strrchr(dir,'\\')=0;both("%d files taken out again.\n",undo(dir));return 0;}
 if(c>1&&!back){if(!GetFullPathNameA(v[1],MAX_PATH,exe,0)||!there(exe)){both("I can't find %s\n",v[1]);return 1;}for(int i=0;i<games;i++)if(!_strnicmp(exe,g[i].dir,strlen(g[i].dir))&&exe[strlen(g[i].dir)]=='\\')id=g[i].id;}
 else{if(!games){both("I can't find any Steam game. Install one in Steam first, or drag the game's .exe file onto %s.\n",back?"5-take-the-parts-out":"2-play");return 1;}
  both(back?"Which game should lose the kit's files?\n\n":"Which game?\n\n");for(int i=0;i<games;i++)both("  %d  %s\n",i+1,g[i].name);both("\n");int i=ask("Type the number and press Enter",games);if(i<0)return 1;both("%s\n",g[i].name);id=g[i].id;search(g[i].dir,0);
  if(back){int n=0;for(int k=0;k<progs;k++){strcpy(dir,p[k].path);*strrchr(dir,'\\')=0;n+=undo(dir);}both("%d files taken out again.\n",n);return 0;}
  if(!progs){both("There is no .exe file in %s. Is the download finished?\n",g[i].dir);return 1;}
  qsort(p,progs,sizeof*p,cmp);int good=0;while(good<progs&&!p[good].minus)good++;if(!good)good=progs;if(good>9)good=9;int k=0;
  if(good>1){both("\nIt has more than one program. The first one is my best guess.\n\n");for(int j=0;j<good;j++)both("  %d  %s\n",j+1,p[j].path+strlen(g[i].dir)+1);both("\n");k=ask("Which one? Just press Enter for the first",good);if(k<0)return 1;}strcpy(exe,p[k].path);}
 both("\nLooking at the game and putting the 3D parts next to it, that can take a minute ...\n");strcpy(dir,exe);*strrchr(dir,'\\')=0;int b=bits(exe);doors(exe,d);both("\n%s\n%d-bit, mentions:%s\n",exe,b,*d?d:" nothing I know");
 small=b==32;if(b==64||small){undo(dir);/* parts of an older kit */snprintf(f,sizeof f,"%s\\"LIST,dir);FILE*l=fopen(f,"a");int n=place(small?KIT"3d32\\":KIT"3d\\",dir,0,l);n+=place(small?KIT"runtime32\\":KIT"runtime\\",dir,1,l);
  snprintf(f,sizeof f,"%s\\steam_appid.txt",dir);if(id&&!there(f)){FILE*a=fopen(f,"w");if(a){fprintf(a,"%d",id);fclose(a);if(l)fprintf(l,"steam_appid.txt\n");}}if(l)fclose(l);both("%d parts put next to it.\n",n);}
 else both("This program is of a kind the kit doesn't know, so it has to manage with what PawOS has.\n");
 /* the processor draws: a small window helps old games most. These are EA's own start options */
 const char*more="";{const char*n=strrchr(exe,'\\')+1;if(!_strnicmp(n,"Sims2",5)){more=" -w -r800x600";both("The Sims 2 starts in an 800x600 window, because small pictures are drawn faster.\n");}}
 both("\nStarting. Steam should be open and signed in. The first picture can take minutes, because the processor draws.\n");
 snprintf(f,sizeof f,KIT"logs\\game-output.txt");SECURITY_ATTRIBUTES sa={sizeof sa,0,TRUE};HANDLE o=CreateFileA(f,GENERIC_WRITE,FILE_SHARE_READ,&sa,CREATE_ALWAYS,0,0);
 STARTUPINFOA si={sizeof si};PROCESS_INFORMATION pi;si.dwFlags=STARTF_USESTDHANDLES;si.hStdOutput=si.hStdError=o;si.hStdInput=GetStdHandle(STD_INPUT_HANDLE);char line[MAX_PATH+40];snprintf(line,sizeof line,"\"%s\"%s",exe,more);DWORD at=GetTickCount(),code=0;
 if(!CreateProcessA(exe,line,0,0,TRUE,0,0,dir,&si,&pi)){both("It didn't start (error %lu).\n",GetLastError());return 1;}
 WaitForSingleObject(pi.hProcess,INFINITE);GetExitCodeProcess(pi.hProcess,&code);both("\nThe game ended after %lu seconds with code %lx.\n",(GetTickCount()-at)/1000,code);
 both("If it closed right away: the parts are in place now, so try the Play button in Steam too.\nThen run 3-save-logs.\n");return 0;}
