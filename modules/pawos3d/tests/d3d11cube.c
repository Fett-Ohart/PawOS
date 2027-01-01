/* PawOS 3D test: a spinning cube through DirectX 11. GPL-2.0-or-later, Rune Paw. */
#define COBJMACROS
#define INITGUID
#include "common.h"
#include <d3d11.h>
#include "vs_dxbc.h"
#include "ps_dxbc.h"
#define T(x) do{HRESULT r_=(x);if(FAILED(r_)){say("FAILED %s = %08lx",#x,(long)r_);return fail();}}while(0)
int main(int ac,char**av){int secs=ac>1?atoi(av[1]):0;AddVectoredExceptionHandler(1,crash);atexit(bye);char dll[MAX_PATH];say("d3d11cube: start, its libraries are loaded");
 HWND w=window("DirectX 11 cube",480,360);step("Loading the graphics driver");DXGI_SWAP_CHAIN_DESC s={0};s.BufferDesc.Width=480;s.BufferDesc.Height=360;s.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;s.SampleDesc.Count=1;s.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;s.BufferCount=2;s.OutputWindow=w;s.Windowed=TRUE;s.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
 GetModuleFileNameA(GetModuleHandleA("d3d11.dll"),dll,sizeof dll);say("DirectX 11 comes from %s",dll);
 ID3D11Device*d;ID3D11DeviceContext*c;IDXGISwapChain*sw;D3D_FEATURE_LEVEL fl;T(D3D11CreateDeviceAndSwapChain(0,D3D_DRIVER_TYPE_HARDWARE,0,0,0,0,D3D11_SDK_VERSION,&s,&sw,&d,&fl,&c));say("DirectX 11 device made, feature level %x",fl);{IDXGIDevice*x;IDXGIAdapter*y;DXGI_ADAPTER_DESC z;if(!ID3D11Device_QueryInterface(d,&IID_IDXGIDevice,(void**)&x)&&!IDXGIDevice_GetAdapter(x,&y)&&!IDXGIAdapter_GetDesc(y,&z))say("device: %ls",z.Description);}step("Preparing the picture");
 ID3D11Texture2D*bb;ID3D11RenderTargetView*rt;T(IDXGISwapChain_GetBuffer(sw,0,&IID_ID3D11Texture2D,(void**)&bb));T(ID3D11Device_CreateRenderTargetView(d,(ID3D11Resource*)bb,0,&rt));
 static const float v[8][3]={{-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},{-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1}},k[6][3]={{.10f,.75f,.72f},{.95f,.60f,.25f},{.35f,.45f,.95f},{.90f,.90f,.95f},{.80f,.30f,.55f},{.30f,.80f,.40f}};static const int q[24]={0,3,2,1,4,5,6,7,0,1,5,4,3,7,6,2,0,4,7,3,1,2,6,5},t[6]={0,1,2,0,2,3};
 float vb[36][6];int i;for(i=0;i<36;i++){memcpy(vb[i],v[q[i/6*4+t[i%6]]],12);memcpy(vb[i]+3,k[i/6],12);}
 D3D11_BUFFER_DESC bd={sizeof vb,D3D11_USAGE_IMMUTABLE,D3D11_BIND_VERTEX_BUFFER};D3D11_SUBRESOURCE_DATA sd={vb};ID3D11Buffer*b,*cb;T(ID3D11Device_CreateBuffer(d,&bd,&sd,&b));D3D11_BUFFER_DESC cd={64,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER};T(ID3D11Device_CreateBuffer(d,&cd,0,&cb));
 ID3D11VertexShader*vs;ID3D11PixelShader*ps;ID3D11InputLayout*il;T(ID3D11Device_CreateVertexShader(d,vs_dxbc,sizeof vs_dxbc,0,&vs));T(ID3D11Device_CreatePixelShader(d,ps_dxbc,sizeof ps_dxbc,0,&ps));
 D3D11_INPUT_ELEMENT_DESC ie[2]={{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0},{"COLOR",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12}};T(ID3D11Device_CreateInputLayout(d,ie,2,vs_dxbc,sizeof vs_dxbc,&il));say("shaders made");
 D3D11_RASTERIZER_DESC rd={D3D11_FILL_SOLID,D3D11_CULL_BACK,FALSE};rd.DepthClipEnable=TRUE;ID3D11RasterizerState*rs;T(ID3D11Device_CreateRasterizerState(d,&rd,&rs));
 D3D11_VIEWPORT vp={0,0,480,360,0,1};UINT st=24,of=0;float bg[4]={.03f,.04f,.10f,1},m[16];step("Waiting for the first picture");double t0=now();int frames=0;
 while(!quit&&(!secs||frames<4||now()-t0<secs)){pump();matrix(m,now()-t0,480.f/360,1);ID3D11DeviceContext_UpdateSubresource(c,(ID3D11Resource*)cb,0,0,m,0,0);ID3D11DeviceContext_OMSetRenderTargets(c,1,&rt,0);ID3D11DeviceContext_ClearRenderTargetView(c,rt,bg);
  ID3D11DeviceContext_IASetInputLayout(c,il);ID3D11DeviceContext_IASetPrimitiveTopology(c,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ID3D11DeviceContext_IASetVertexBuffers(c,0,1,&b,&st,&of);ID3D11DeviceContext_VSSetShader(c,vs,0,0);ID3D11DeviceContext_VSSetConstantBuffers(c,0,1,&cb);ID3D11DeviceContext_PSSetShader(c,ps,0,0);ID3D11DeviceContext_RSSetState(c,rs);ID3D11DeviceContext_RSSetViewports(c,1,&vp);
  ID3D11DeviceContext_Draw(c,36,0);T(IDXGISwapChain_Present(sw,0,0));if(++frames==4){first_picture();t0=now();}timing(w,"DirectX 11 cube");}
 return ended("d3d11cube",frames);}
