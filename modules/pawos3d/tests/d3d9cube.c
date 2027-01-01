/* d3d9cube.c : a lit, textured cube through DirectX 9's old fixed functions, for SECONDS after the first picture, in a W x H window. GPL-2.0-or-later, Rune Paw.
   d3d9cube [SECONDS [W H]] ; prints the card's name and the frames per second */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
typedef struct{float p[3],n[3],u,v;}V;
static LRESULT CALLBACK wp(HWND w,UINT m,WPARAM a,LPARAM b){if(m==WM_DESTROY)PostQuitMessage(0);return DefWindowProcA(w,m,a,b);}
int main(int c,char**v){int s=c>1&&atoi(v[1])>0?atoi(v[1]):15,W=c>3?atoi(v[2]):800,H=c>3?atoi(v[3]):600;WNDCLASSA k={0,wp,0,0,GetModuleHandleA(0),0,LoadCursor(0,IDC_ARROW),0,0,"d9"};RegisterClassA(&k);RECT r={0,0,W,H};AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,0);
 HWND w=CreateWindowA("d9","DirectX 9 cube",WS_OVERLAPPEDWINDOW|WS_VISIBLE,40,40,r.right-r.left,r.bottom-r.top,0,0,k.hInstance,0);
 IDirect3D9*d=Direct3DCreate9(D3D_SDK_VERSION);if(!d){puts("FAIL no Direct3D 9");return 1;}D3DADAPTER_IDENTIFIER9 id;if(!IDirect3D9_GetAdapterIdentifier(d,0,0,&id))printf("card: %s (%04lx:%04lx)\n",id.Description,id.VendorId,id.DeviceId);
 D3DCAPS9 cp;IDirect3D9_GetDeviceCaps(d,0,D3DDEVTYPE_HAL,&cp);printf("shaders: vs %lx ps %lx\n",cp.VertexShaderVersion&0xffff,cp.PixelShaderVersion&0xffff);
 D3DPRESENT_PARAMETERS pp={W,H,D3DFMT_UNKNOWN,1,0,0,D3DSWAPEFFECT_DISCARD,w,TRUE,TRUE,D3DFMT_D24S8,0,0,D3DPRESENT_INTERVAL_IMMEDIATE};IDirect3DDevice9*g;HRESULT h=IDirect3D9_CreateDevice(d,0,D3DDEVTYPE_HAL,w,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,&g);
 if(h){printf("FAIL CreateDevice %08lx\n",h);return 1;}puts("device ready");fflush(stdout);
 IDirect3DTexture9*t;IDirect3DDevice9_CreateTexture(g,64,64,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&t,0);D3DLOCKED_RECT l;IDirect3DTexture9_LockRect(t,0,&l,0,0);for(int y=0;y<64;y++)for(int x=0;x<64;x++)((DWORD*)((char*)l.pBits+y*l.Pitch))[x]=((x^y)&16)?0xffff9040:0xff3060d0;IDirect3DTexture9_UnlockRect(t,0);
 V q[36];int n=0;for(int f=0;f<6;f++){int a=f%3,b=(a+1)%3,e=(a+2)%3;float z=f<3?1:-1;static const float o[6][2]={{-1,-1},{1,-1},{1,1},{-1,-1},{1,1},{-1,1}};for(int i=0;i<6;i++){V*x=&q[n++];ZeroMemory(x,sizeof*x);x->p[a]=z;x->p[b]=o[i][0]*z;x->p[e]=o[i][1];x->n[a]=z;x->u=(o[i][0]+1)/2;x->v=(o[i][1]+1)/2;}}
 DWORD t0=GetTickCount(),fr=0;MSG m;for(;;){while(PeekMessageA(&m,0,0,0,PM_REMOVE)){if(m.message==WM_QUIT)goto done;DispatchMessageA(&m);}float a=(GetTickCount()-t0)/1000.f;if(fr>=4&&a>s)break;float C=cosf(a),S=sinf(a),C2=cosf(.6f),S2=sinf(.6f);
  D3DMATRIX M={{{C,S*S2,-S*C2,0,0,C2,S2,0,S,-C*S2,C*C2,0,0,0,5,1}}},I={{{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}}},P={{{1.8f*H/W,0,0,0,0,1.8f,0,0,0,0,1.01f,1,0,0,-1.01f,0}}};
  IDirect3DDevice9_Clear(g,0,0,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff101830,1,0);IDirect3DDevice9_BeginScene(g);IDirect3DDevice9_SetTransform(g,D3DTS_WORLD,&M);IDirect3DDevice9_SetTransform(g,D3DTS_VIEW,&I);IDirect3DDevice9_SetTransform(g,D3DTS_PROJECTION,&P);
  D3DLIGHT9 L={D3DLIGHT_DIRECTIONAL,{1,1,1,1}};L.Direction.x=.3f;L.Direction.y=-.4f;L.Direction.z=1;IDirect3DDevice9_SetLight(g,0,&L);IDirect3DDevice9_LightEnable(g,0,TRUE);D3DMATERIAL9 mt={{1,1,1,1},{1,1,1,1}};IDirect3DDevice9_SetMaterial(g,&mt);IDirect3DDevice9_SetRenderState(g,D3DRS_AMBIENT,0x404040);IDirect3DDevice9_SetRenderState(g,D3DRS_CULLMODE,D3DCULL_NONE);
  IDirect3DDevice9_SetTexture(g,0,(IDirect3DBaseTexture9*)t);IDirect3DDevice9_SetSamplerState(g,0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);IDirect3DDevice9_SetSamplerState(g,0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);IDirect3DDevice9_SetFVF(g,D3DFVF_XYZ|D3DFVF_NORMAL|D3DFVF_TEX1);IDirect3DDevice9_DrawPrimitiveUP(g,D3DPT_TRIANGLELIST,12,q,sizeof(V));IDirect3DDevice9_EndScene(g);
  h=IDirect3DDevice9_Present(g,0,0,0,0);if(h){printf("FAIL Present %08lx\n",h);return 1;}if(++fr==4){printf("first pictures after %.1f s\n",(GetTickCount()-t0)/1000.f);fflush(stdout);t0=GetTickCount();}}
done:;float a=(GetTickCount()-t0)/1000.f;printf("DirectX 9 cube: %lu frames in %.1f s, %.1f a second\n",fr-4,a,(fr-4)/a);return 0;}
