/* PawOS 3D test: a spinning cube through DirectX 12. GPL-2.0-or-later, Rune Paw. */
#define COBJMACROS
#define INITGUID
#define WIDL_C_INLINE_WRAPPERS
#include "common.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include "vs_dxbc.h"
#include "ps_dxbc.h"
#define T(x) do{HRESULT r_=(x);if(FAILED(r_)){say("FAILED %s = %08lx",#x,(long)r_);return 1;}}while(0)
int main(int ac,char**av){int secs=ac>1?atoi(av[1]):0;AddVectoredExceptionHandler(1,crash);atexit(bye);say("d3d12cube: start");
 HWND w=window("d3d12cube",480,360);ID3D12Device*d;IDXGIFactory4*f;T(CreateDXGIFactory1(&IID_IDXGIFactory4,(void**)&f));IDXGIAdapter1*ad;T(IDXGIFactory4_EnumAdapters1(f,0,&ad));DXGI_ADAPTER_DESC1 de;IDXGIAdapter1_GetDesc1(ad,&de);say("adapter: %ls",de.Description);
 T(D3D12CreateDevice((IUnknown*)ad,D3D_FEATURE_LEVEL_11_0,&IID_ID3D12Device,(void**)&d));say("DirectX 12 device made");
 D3D12_COMMAND_QUEUE_DESC qd={D3D12_COMMAND_LIST_TYPE_DIRECT};ID3D12CommandQueue*q;T(ID3D12Device_CreateCommandQueue(d,&qd,&IID_ID3D12CommandQueue,(void**)&q));
 DXGI_SWAP_CHAIN_DESC1 sd={480,360,DXGI_FORMAT_B8G8R8A8_UNORM,FALSE,{1,0},DXGI_USAGE_RENDER_TARGET_OUTPUT,2,DXGI_SCALING_STRETCH,DXGI_SWAP_EFFECT_FLIP_DISCARD};IDXGISwapChain1*s1;IDXGISwapChain3*sw;T(IDXGIFactory4_CreateSwapChainForHwnd(f,(IUnknown*)q,w,&sd,0,0,&s1));T(IDXGISwapChain1_QueryInterface(s1,&IID_IDXGISwapChain3,(void**)&sw));say("swap chain made");
 D3D12_DESCRIPTOR_HEAP_DESC hd={D3D12_DESCRIPTOR_HEAP_TYPE_RTV,2};ID3D12DescriptorHeap*rh;T(ID3D12Device_CreateDescriptorHeap(d,&hd,&IID_ID3D12DescriptorHeap,(void**)&rh));D3D12_CPU_DESCRIPTOR_HANDLE h0;
#ifdef WIDL_EXPLICIT_AGGREGATE_RETURNS
 ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rh,&h0);
#else
 h0=ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rh);
#endif
 UINT hs=ID3D12Device_GetDescriptorHandleIncrementSize(d,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);ID3D12Resource*bb[2];int i;for(i=0;i<2;i++){T(IDXGISwapChain3_GetBuffer(sw,i,&IID_ID3D12Resource,(void**)&bb[i]));D3D12_CPU_DESCRIPTOR_HANDLE h={h0.ptr+i*hs};ID3D12Device_CreateRenderTargetView(d,bb[i],0,h);}
 D3D12_ROOT_PARAMETER rp={D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS};rp.Constants.Num32BitValues=16;D3D12_ROOT_SIGNATURE_DESC rs={1,&rp,0,0,D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};ID3DBlob*rb,*eb;T(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&rb,&eb));ID3D12RootSignature*sig;T(ID3D12Device_CreateRootSignature(d,0,ID3D10Blob_GetBufferPointer(rb),ID3D10Blob_GetBufferSize(rb),&IID_ID3D12RootSignature,(void**)&sig));
 D3D12_INPUT_ELEMENT_DESC ie[2]={{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0},{"COLOR",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12}};D3D12_GRAPHICS_PIPELINE_STATE_DESC pd={0};pd.pRootSignature=sig;pd.VS.pShaderBytecode=vs_dxbc;pd.VS.BytecodeLength=sizeof vs_dxbc;pd.PS.pShaderBytecode=ps_dxbc;pd.PS.BytecodeLength=sizeof ps_dxbc;pd.BlendState.RenderTarget[0].RenderTargetWriteMask=15;pd.SampleMask=~0u;pd.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;pd.RasterizerState.CullMode=D3D12_CULL_MODE_BACK;pd.RasterizerState.DepthClipEnable=TRUE;pd.InputLayout.pInputElementDescs=ie;pd.InputLayout.NumElements=2;pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;pd.NumRenderTargets=1;pd.RTVFormats[0]=DXGI_FORMAT_B8G8R8A8_UNORM;pd.SampleDesc.Count=1;ID3D12PipelineState*ps;T(ID3D12Device_CreateGraphicsPipelineState(d,&pd,&IID_ID3D12PipelineState,(void**)&ps));say("shaders made");
 static const float v[8][3]={{-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},{-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1}},k[6][3]={{.10f,.75f,.72f},{.95f,.60f,.25f},{.35f,.45f,.95f},{.90f,.90f,.95f},{.80f,.30f,.55f},{.30f,.80f,.40f}};static const int qd4[24]={0,3,2,1,4,5,6,7,0,1,5,4,3,7,6,2,0,4,7,3,1,2,6,5},t[6]={0,1,2,0,2,3};float vb[36][6];for(i=0;i<36;i++){memcpy(vb[i],v[qd4[i/6*4+t[i%6]]],12);memcpy(vb[i]+3,k[i/6],12);}
 D3D12_HEAP_PROPERTIES hp={D3D12_HEAP_TYPE_UPLOAD};D3D12_RESOURCE_DESC bd={D3D12_RESOURCE_DIMENSION_BUFFER,0,sizeof vb,1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};ID3D12Resource*b;void*p;T(ID3D12Device_CreateCommittedResource(d,&hp,0,&bd,D3D12_RESOURCE_STATE_GENERIC_READ,0,&IID_ID3D12Resource,(void**)&b));T(ID3D12Resource_Map(b,0,0,&p));memcpy(p,vb,sizeof vb);ID3D12Resource_Unmap(b,0,0);D3D12_VERTEX_BUFFER_VIEW vv={ID3D12Resource_GetGPUVirtualAddress(b),sizeof vb,24};
 ID3D12CommandAllocator*al;ID3D12GraphicsCommandList*c;T(ID3D12Device_CreateCommandAllocator(d,D3D12_COMMAND_LIST_TYPE_DIRECT,&IID_ID3D12CommandAllocator,(void**)&al));T(ID3D12Device_CreateCommandList(d,0,D3D12_COMMAND_LIST_TYPE_DIRECT,al,ps,&IID_ID3D12GraphicsCommandList,(void**)&c));T(ID3D12GraphicsCommandList_Close(c));ID3D12Fence*fe;T(ID3D12Device_CreateFence(d,0,D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void**)&fe));HANDLE ev=CreateEventA(0,0,0,0);UINT64 n=0;
 D3D12_VIEWPORT vp={0,0,480,360,0,1};D3D12_RECT sc={0,0,480,360};float bg[4]={.03f,.04f,.10f,1},m[16];double t0=now();int frames=0;
 while(!quit&&(!secs||now()-t0<secs)){pump();matrix(m,now()-t0,480.f/360,1);UINT x=IDXGISwapChain3_GetCurrentBackBufferIndex(sw);T(ID3D12CommandAllocator_Reset(al));T(ID3D12GraphicsCommandList_Reset(c,al,ps));
  D3D12_RESOURCE_BARRIER br={0};br.Transition.pResource=bb[x];br.Transition.Subresource=~0u;br.Transition.StateBefore=D3D12_RESOURCE_STATE_PRESENT;br.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;ID3D12GraphicsCommandList_ResourceBarrier(c,1,&br);D3D12_CPU_DESCRIPTOR_HANDLE h={h0.ptr+x*hs};
  ID3D12GraphicsCommandList_OMSetRenderTargets(c,1,&h,FALSE,0);ID3D12GraphicsCommandList_ClearRenderTargetView(c,h,bg,0,0);ID3D12GraphicsCommandList_SetGraphicsRootSignature(c,sig);ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(c,0,16,m,0);ID3D12GraphicsCommandList_RSSetViewports(c,1,&vp);ID3D12GraphicsCommandList_RSSetScissorRects(c,1,&sc);ID3D12GraphicsCommandList_IASetPrimitiveTopology(c,D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ID3D12GraphicsCommandList_IASetVertexBuffers(c,0,1,&vv);ID3D12GraphicsCommandList_DrawInstanced(c,36,1,0,0);
  br.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;br.Transition.StateAfter=D3D12_RESOURCE_STATE_PRESENT;ID3D12GraphicsCommandList_ResourceBarrier(c,1,&br);T(ID3D12GraphicsCommandList_Close(c));ID3D12CommandList*cl=(ID3D12CommandList*)c;ID3D12CommandQueue_ExecuteCommandLists(q,1,&cl);T(IDXGISwapChain3_Present(sw,0,0));T(ID3D12CommandQueue_Signal(q,fe,++n));if(ID3D12Fence_GetCompletedValue(fe)<n){T(ID3D12Fence_SetEventOnCompletion(fe,n,ev));WaitForSingleObject(ev,INFINITE);}if(!frames++)say("first frame shown");timing(w,"DirectX 12 cube");}
 say("d3d12cube: %d frames, bye",frames);return 0;}
