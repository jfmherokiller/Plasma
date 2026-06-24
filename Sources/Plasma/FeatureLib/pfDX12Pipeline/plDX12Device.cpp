/*==LICENSE==*

CyanWorlds.com Engine - MMOG client, server and tools
Copyright (C) 2011  Cyan Worlds, Inc.

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.

Additional permissions under GNU GPL version 3 section 7

If you modify this Program, or any covered work, by linking or
combining it with any of RAD Game Tools Bink SDK, Autodesk 3ds Max SDK,
NVIDIA PhysX SDK, Microsoft DirectX SDK, OpenSSL library, Independent
JPEG Group JPEG library, Microsoft Windows Media SDK, or Apple QuickTime SDK
(or a modified version of those libraries),
containing parts covered by the terms of the Bink SDK EULA, 3ds Max EULA,
PhysX SDK EULA, DirectX SDK EULA, OpenSSL and SSLeay licenses, IJG
JPEG Library README, Windows Media SDK EULA, or QuickTime SDK EULA, the
licensors of this Program grant you additional
permission to convey the resulting work. Corresponding Source for a
non-source form of such a combination shall include the source code for
the parts of OpenSSL and IJG JPEG Library used as well as that of the covered
work.

You can contact Cyan Worlds, Inc. by email legal@cyan.com
 or by snail mail at:
      Cyan Worlds, Inc.
      14617 N Newport Hwy
      Mead, WA   99021

*==LICENSE==*/

#include "plDX12Device.h"

#include "plDrawable/plGBufferGroup.h"
#include "plGImage/plBitmap.h"
#include "plGImage/plMipmap.h"

#include <string_theory/format>
#include <d3dcompiler.h>
#include <cstring>

#ifndef PLASMA_EXTERNAL_RELEASE
#   include <dxgidebug.h>
#endif

using Microsoft::WRL::ComPtr;

// Convenience: bail out of InitDevice with an error message on a failed HRESULT.
#define DX_FAIL(hr, msg)                                                    \
    do {                                                                    \
        if (FAILED(hr)) {                                                   \
            fErrorMsg = ST::format("{} (hr=0x{x})", msg, (uint32_t)(hr));   \
            return false;                                                   \
        }                                                                   \
    } while (0)

plDX12Device::plDX12Device()
    : fErrorMsg(),
      fPipeline(),
      fRtvDescriptorSize(),
      fCmdList(),
      fFenceEvent(nullptr),
      fFrameIndex(),
      fWindow(nullptr),
      fWidth(),
      fHeight(),
      fVSync(),
      fInited(false),
      fRecording(false),
      fWorldReady(false),
      fSrvIncrement(),
      fSrvCapacity(2048),
      fSrvNextFree(),
      fWhiteSrvSlot(plDX12TextureRef::kInvalidSlot),
      fRaytracingTier(D3D12_RAYTRACING_TIER_NOT_SUPPORTED)
{
    fFenceValue = 0;

    // Default clear: opaque black.
    fClearColor[0] = 0.f;
    fClearColor[1] = 0.f;
    fClearColor[2] = 0.f;
    fClearColor[3] = 1.f;
}

plDX12Device::~plDX12Device()
{
    Shutdown();
}

bool plDX12Device::IGetHardwareAdapter(IDXGIFactory4* factory, IDXGIAdapter1** outAdapter)
{
    *outAdapter = nullptr;

    ComPtr<IDXGIFactory6> factory6;
    if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&factory6)))) {
        // Prefer the highest-performance (discrete) adapter.
        for (UINT i = 0;
             factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                  IID_PPV_ARGS(outAdapter)) != DXGI_ERROR_NOT_FOUND;
             ++i)
        {
            DXGI_ADAPTER_DESC1 desc;
            (*outAdapter)->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                continue;
            if (SUCCEEDED(D3D12CreateDevice(*outAdapter, D3D_FEATURE_LEVEL_11_0,
                                            __uuidof(ID3D12Device), nullptr)))
                return true;
        }
    }

    // Fallback: enumerate in default order.
    for (UINT i = 0; factory->EnumAdapters1(i, outAdapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc;
        (*outAdapter)->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            continue;
        if (SUCCEEDED(D3D12CreateDevice(*outAdapter, D3D_FEATURE_LEVEL_11_0,
                                        __uuidof(ID3D12Device), nullptr)))
            return true;
    }

    return false;
}

bool plDX12Device::InitDevice(HWND window, uint32_t width, uint32_t height, bool vsync)
{
    fWindow = window;
    fWidth  = width  ? width  : 1;
    fHeight = height ? height : 1;
    fVSync  = vsync;

    UINT factoryFlags = 0;

#ifndef PLASMA_EXTERNAL_RELEASE
    // Enable the debug layer in internal builds (no-op if not installed).
    {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
    }
#endif

    DX_FAIL(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&fFactory)),
            ST_LITERAL("Failed to create DXGI factory"));

    ComPtr<IDXGIAdapter1> adapter;
    if (!IGetHardwareAdapter(fFactory.Get(), &adapter)) {
        fErrorMsg = ST_LITERAL("No Direct3D 12 capable adapter found");
        return false;
    }

    DX_FAIL(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&fD3DDevice)),
            ST_LITERAL("Failed to create D3D12 device"));

    // --- Phase 3 (DXR) capability probe ------------------------------------
    // Ask the device whether it supports hardware ray tracing. This is purely
    // informational right now: it records the tier so the acceleration-structure
    // / RT-pipeline work can gate on SupportsRaytracing(). Failing the query just
    // leaves the tier at NOT_SUPPORTED (older driver / no ID3D12Device5).
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 opt5 = {};
        if (SUCCEEDED(fD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,
                                                      &opt5, sizeof(opt5)))) {
            fRaytracingTier = opt5.RaytracingTier;
        }
#ifndef PLASMA_EXTERNAL_RELEASE
        OutputDebugStringA(SupportsRaytracing()
            ? (fRaytracingTier >= D3D12_RAYTRACING_TIER_1_1
                ? "[plDX12Device] DXR supported: Raytracing Tier 1.1\n"
                : "[plDX12Device] DXR supported: Raytracing Tier 1.0\n")
            : "[plDX12Device] DXR NOT supported on this adapter (Tier <1.0)\n");
#endif
    }

    // Direct command queue.
    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type  = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    DX_FAIL(fD3DDevice->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&fCmdQueue)),
            ST_LITERAL("Failed to create command queue"));

    // Flip-model swapchain.
    DXGI_SWAP_CHAIN_DESC1 scDesc = {};
    scDesc.BufferCount = kNumFrames;
    scDesc.Width       = fWidth;
    scDesc.Height      = fHeight;
    scDesc.Format      = DXGI_FORMAT_R8G8B8A8_UNORM;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scDesc.SampleDesc.Count = 1;

    ComPtr<IDXGISwapChain1> swapChain1;
    DX_FAIL(fFactory->CreateSwapChainForHwnd(fCmdQueue.Get(), fWindow, &scDesc,
                                             nullptr, nullptr, &swapChain1),
            ST_LITERAL("Failed to create swapchain"));

    // We handle Alt+Enter ourselves through Plasma's display code.
    fFactory->MakeWindowAssociation(fWindow, DXGI_MWA_NO_ALT_ENTER);

    DX_FAIL(swapChain1.As(&fSwapChain), ST_LITERAL("Failed to query IDXGISwapChain3"));
    fFrameIndex = fSwapChain->GetCurrentBackBufferIndex();

    // RTV descriptor heap.
    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
    rtvHeapDesc.NumDescriptors = kNumFrames;
    rtvHeapDesc.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    DX_FAIL(fD3DDevice->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&fRtvHeap)),
            ST_LITERAL("Failed to create RTV heap"));
    fRtvDescriptorSize =
        fD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    if (!ICreateSwapChainResources())
        return false;

    if (!ICreateDepthBuffer())
        return false;

    // Per-frame command allocators + a single command list.
    for (UINT i = 0; i < kNumFrames; ++i) {
        DX_FAIL(fD3DDevice->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                   IID_PPV_ARGS(&fCmdAllocators[i])),
                ST_LITERAL("Failed to create command allocator"));
    }

    DX_FAIL(fD3DDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                          fCmdAllocators[fFrameIndex].Get(), nullptr,
                                          IID_PPV_ARGS(&fCmdList)),
            ST_LITERAL("Failed to create command list"));
    // Command lists open in the recording state; close until BeginFrame.
    fCmdList->Close();

    // Fence + event for CPU/GPU sync.
    DX_FAIL(fD3DDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fFence)),
            ST_LITERAL("Failed to create fence"));
    fFenceValue = 0;
    fFenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (fFenceEvent == nullptr) {
        fErrorMsg = ST_LITERAL("Failed to create fence event");
        return false;
    }

    // Texture support (SRV heap + white fallback). Needed before the world
    // pipeline binds textures. Non-fatal: degrade to white if it fails.
    if (!ICreateTextureSupport()) {
#ifndef PLASMA_EXTERNAL_RELEASE
        OutputDebugStringA("[plDX12Device] texture support setup FAILED\n");
#endif
    }

    // World geometry pass (Phase 2). Non-fatal if it fails; we just won't draw
    // scene geometry (the device still clears/presents).
    fWorldReady = ICreateWorldPipeline();
#ifndef PLASMA_EXTERNAL_RELEASE
    OutputDebugStringA(fWorldReady
        ? "[plDX12Device] world geometry pipeline ready\n"
        : "[plDX12Device] world geometry pipeline DISABLED (setup failed)\n");
#endif

    fInited = true;
    return true;
}

bool plDX12Device::ICreateSwapChainResources()
{
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = fRtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < kNumFrames; ++i) {
        HRESULT hr = fSwapChain->GetBuffer(i, IID_PPV_ARGS(&fBackBuffers[i]));
        DX_FAIL(hr, ST_LITERAL("Failed to get swapchain back buffer"));

        fD3DDevice->CreateRenderTargetView(fBackBuffers[i].Get(), nullptr, rtvHandle);
        rtvHandle.ptr += fRtvDescriptorSize;
    }
    return true;
}

bool plDX12Device::ICreateDepthBuffer()
{
    // DSV descriptor heap (created once; reused across resizes).
    if (!fDsvHeap) {
        D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc = {};
        dsvHeapDesc.NumDescriptors = 1;
        dsvHeapDesc.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        dsvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        DX_FAIL(fD3DDevice->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&fDsvHeap)),
                ST_LITERAL("Failed to create DSV heap"));
    }

    fDepthBuffer.Reset();

    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
    heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    heapProps.CreationNodeMask = 1;
    heapProps.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC depthDesc = {};
    depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depthDesc.Width  = fWidth;
    depthDesc.Height = fHeight;
    depthDesc.DepthOrArraySize = 1;
    depthDesc.MipLevels = 1;
    depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clearValue = {};
    clearValue.Format = DXGI_FORMAT_D32_FLOAT;
    clearValue.DepthStencil.Depth = 1.0f;
    clearValue.DepthStencil.Stencil = 0;

    DX_FAIL(fD3DDevice->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE,
                                                &depthDesc, D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                                &clearValue, IID_PPV_ARGS(&fDepthBuffer)),
            ST_LITERAL("Failed to create depth buffer"));

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    dsvDesc.Flags = D3D12_DSV_FLAG_NONE;
    fD3DDevice->CreateDepthStencilView(fDepthBuffer.Get(), &dsvDesc,
        fDsvHeap->GetCPUDescriptorHandleForHeapStart());

    return true;
}

// ===========================================================================
// Phase 2: world geometry pass
// ===========================================================================
namespace {
    // World shader: transform by a row-major MVP (root constants) and modulate a
    // texture by a per-span diffuse color. The diffuse SOURCE depends on the
    // span's lighting method (plSpan::kLiteMask), passed in shadeParams.x:
    //   0 -> material-lit (GUI / kLiteMaterial): use matColor (layer color/opacity).
    //   1 -> vertex-lit  (kLiteVtxPreshaded / kLiteVtxNonPreshaded): use the
    //        per-vertex diffuse, which already carries the baked / lightmapped
    //        lighting. This is what makes age geometry render lit instead of flat.
    // Mirrors the legacy fixed-function DIFFUSEMATERIALSOURCE = MATERIAL vs COLOR1.
    const char* kWorldHLSL = R"(
        cbuffer Transforms : register(b0) { row_major float4x4 mvp; };
        cbuffer Material   : register(b1) { float4 matColor; float4 shadeParams; };
        Texture2D    gTex : register(t0);
        SamplerState gSmp : register(s0);

        struct VSInput { float3 pos : POSITION; float4 color : COLOR; float2 uv : TEXCOORD0; };
        struct PSInput { float4 pos : SV_POSITION; float4 color : COLOR; float2 uv : TEXCOORD0; };

        PSInput VSMain(VSInput input) {
            PSInput o;
            o.pos   = mul(mvp, float4(input.pos, 1.0f));
            o.color = input.color;
            o.uv    = input.uv;
            return o;
        }

        float4 PSMain(PSInput input) : SV_TARGET {
            float4 base;
            if (shadeParams.x > 0.5f) {
                // Vertex-lit: per-vertex diffuse carries baked/lightmapped color.
                base = input.color;
                base.a *= matColor.a;   // fold in the layer opacity
            } else {
                // Material-lit (GUI/default): texture modulated by the layer color.
                base = matColor;
            }
            return gTex.Sample(gSmp, input.uv) * base;
        }
    )";
}

bool plDX12Device::ICreateWorldPipeline()
{
    auto logFail = [](const char* what, ID3DBlob* blob) {
        OutputDebugStringA("[plDX12Device] world pipeline setup FAILED: ");
        OutputDebugStringA(what);
        OutputDebugStringA("\n");
        if (blob && blob->GetBufferSize() > 0) {
            OutputDebugStringA(static_cast<const char*>(blob->GetBufferPointer()));
            OutputDebugStringA("\n");
        }
    };

    // Root signature:
    //   param 0: 16 root constants (the 4x4 MVP) at b0, vertex stage.
    //   param 1: a descriptor table with one SRV (t0), pixel stage.
    //   static sampler s0 (linear, wrap), pixel stage.
    D3D12_DESCRIPTOR_RANGE srvRange = {};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 1;
    srvRange.BaseShaderRegister = 0;
    srvRange.RegisterSpace = 0;
    srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER rootParams[3] = {};
    rootParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rootParams[0].Constants.ShaderRegister = 0;   // b0: MVP
    rootParams[0].Constants.RegisterSpace = 0;
    rootParams[0].Constants.Num32BitValues = 16;
    rootParams[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    rootParams[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rootParams[1].Constants.ShaderRegister = 1;   // b1: matColor(4) + shadeParams(4)
    rootParams[1].Constants.RegisterSpace = 0;
    rootParams[1].Constants.Num32BitValues = 8;
    rootParams[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    rootParams[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParams[2].DescriptorTable.NumDescriptorRanges = 1;
    rootParams[2].DescriptorTable.pDescriptorRanges = &srvRange;
    rootParams[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderRegister = 0;
    sampler.RegisterSpace = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rootDesc = {};
    rootDesc.NumParameters = _countof(rootParams);
    rootDesc.pParameters = rootParams;
    rootDesc.NumStaticSamplers = 1;
    rootDesc.pStaticSamplers = &sampler;
    rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> sigBlob, sigErr;
    if (FAILED(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1,
                                           &sigBlob, &sigErr))) {
        logFail("D3D12SerializeRootSignature", sigErr.Get());
        return false;
    }
    if (FAILED(fD3DDevice->CreateRootSignature(0, sigBlob->GetBufferPointer(),
                                               sigBlob->GetBufferSize(),
                                               IID_PPV_ARGS(&fWorldRootSig)))) {
        logFail("CreateRootSignature", nullptr);
        return false;
    }

    UINT compileFlags = 0;
#ifndef PLASMA_EXTERNAL_RELEASE
    compileFlags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
    ComPtr<ID3DBlob> vs, ps, err;
    if (FAILED(D3DCompile(kWorldHLSL, std::strlen(kWorldHLSL), nullptr, nullptr,
                          nullptr, "VSMain", "vs_5_0", compileFlags, 0, &vs, &err))) {
        logFail("D3DCompile(VSMain)", err.Get());
        return false;
    }
    if (FAILED(D3DCompile(kWorldHLSL, std::strlen(kWorldHLSL), nullptr, nullptr,
                          nullptr, "PSMain", "ps_5_0", compileFlags, 0, &ps, &err))) {
        logFail("D3DCompile(PSMain)", err.Get());
        return false;
    }

    // Position is always at byte 0; diffuse color always at byte 24
    // (pos[12] + normal[12]) for static, non-skinned verts -> works for every
    // vertex format. Diffuse is stored as 0xAARRGGBB, which B8G8R8A8_UNORM reads
    // back as (R,G,B,A) correctly.
    // First UV channel sits right after pos(12)+normal(12)+diffuse(4)+specular(4) = 32.
    // Valid for any format with >=1 UV (GUI + most world geometry). 0-UV formats
    // would misread here - gate per-format later (TODO).
    D3D12_INPUT_ELEMENT_DESC layout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_B8G8R8A8_UNORM,  0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = {};
    pso.pRootSignature = fWorldRootSig.Get();
    pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    pso.InputLayout = { layout, _countof(layout) };
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.SampleMask = UINT_MAX;
    pso.SampleDesc.Count = 1;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;

    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;  // winding TBD; cull later
    pso.RasterizerState.DepthClipEnable = TRUE;

    // Depth test on, LESS_EQUAL so co-planar GUI quads don't discard each other.
    // (Depth WRITE is toggled per blend mode below.)
    pso.DepthStencilState.DepthEnable = TRUE;
    pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    pso.DepthStencilState.StencilEnable = FALSE;

    // Build one PSO per blend mode, varying only the blend state + depth write.
    for (int mode = 0; mode < kNumDX12WorldBlends; ++mode) {
        D3D12_RENDER_TARGET_BLEND_DESC& rt = pso.BlendState.RenderTarget[0];
        rt = {};
        rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        rt.BlendOp = D3D12_BLEND_OP_ADD;
        rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D12_BLEND_ONE;
        rt.DestBlendAlpha = D3D12_BLEND_ZERO;

        switch (mode) {
        case kDX12BlendOpaque:
            rt.BlendEnable = FALSE;
            pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            break;
        case kDX12BlendAlpha:
            rt.BlendEnable = TRUE;
            rt.SrcBlend  = D3D12_BLEND_SRC_ALPHA;
            rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            break;
        case kDX12BlendAdd:
            rt.BlendEnable = TRUE;
            rt.SrcBlend  = D3D12_BLEND_SRC_ALPHA;
            rt.DestBlend = D3D12_BLEND_ONE;
            pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            break;
        case kDX12BlendMult:
            rt.BlendEnable = TRUE;
            rt.SrcBlend  = D3D12_BLEND_DEST_COLOR;
            rt.DestBlend = D3D12_BLEND_ZERO;
            pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            break;
        }

        if (FAILED(fD3DDevice->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&fWorldPSO[mode])))) {
            logFail("CreateGraphicsPipelineState", nullptr);
            return false;
        }
    }

    return true;
}

void plDX12Device::SetupWorldPass()
{
    if (!fRecording || !fWorldReady)
        return;

    if (fSrvHeap) {
        ID3D12DescriptorHeap* heaps[] = { fSrvHeap.Get() };
        fCmdList->SetDescriptorHeaps(_countof(heaps), heaps);
    }
    fCmdList->SetGraphicsRootSignature(fWorldRootSig.Get());
    fCmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // PSO is set per-draw in DrawIndexedSpan (varies by blend mode).
}

void plDX12Device::DrawIndexedSpan(const D3D12_VERTEX_BUFFER_VIEW& vb, const D3D12_INDEX_BUFFER_VIEW& ib,
                                   const float* mvp, const float* matColor, float useVtxColor,
                                   D3D12_GPU_DESCRIPTOR_HANDLE texSrv,
                                   int blendMode, uint32_t indexCount, uint32_t startIndex)
{
    if (!fRecording || !fWorldReady || indexCount == 0)
        return;

    if (blendMode < 0 || blendMode >= kNumDX12WorldBlends)
        blendMode = kDX12BlendOpaque;
    fCmdList->SetPipelineState(fWorldPSO[blendMode].Get());

    // b1 = matColor (4 floats @ offset 0) + shadeParams (4 floats @ offset 4);
    // shadeParams.x selects the diffuse source (1 = per-vertex, 0 = material).
    const float shadeParams[4] = { useVtxColor, 0.f, 0.f, 0.f };
    fCmdList->SetGraphicsRoot32BitConstants(0, 16, mvp, 0);
    fCmdList->SetGraphicsRoot32BitConstants(1, 4, matColor, 0);
    fCmdList->SetGraphicsRoot32BitConstants(1, 4, shadeParams, 4);
    if (texSrv.ptr)
        fCmdList->SetGraphicsRootDescriptorTable(2, texSrv);
    fCmdList->IASetVertexBuffers(0, 1, &vb);
    fCmdList->IASetIndexBuffer(&ib);
    fCmdList->DrawIndexedInstanced(indexCount, 1, startIndex, 0, 0);
}

// ===========================================================================
// Phase 2: texture support
// ===========================================================================

uint32_t plDX12Device::IAllocSrvSlot()
{
    if (fSrvNextFree >= fSrvCapacity)
        return plDX12TextureRef::kInvalidSlot;
    return fSrvNextFree++;
}

D3D12_CPU_DESCRIPTOR_HANDLE plDX12Device::ISrvCpuHandle(uint32_t slot) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE h = fSrvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += SIZE_T(slot) * fSrvIncrement;
    return h;
}

D3D12_GPU_DESCRIPTOR_HANDLE plDX12Device::ISrvGpuHandle(uint32_t slot) const
{
    D3D12_GPU_DESCRIPTOR_HANDLE h = fSrvHeap->GetGPUDescriptorHandleForHeapStart();
    h.ptr += UINT64(slot) * fSrvIncrement;
    return h;
}

bool plDX12Device::ICreateTextureSupport()
{
    // Shader-visible SRV heap (bump-allocated).
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc = {};
    srvDesc.NumDescriptors = fSrvCapacity;
    srvDesc.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    DX_FAIL(fD3DDevice->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&fSrvHeap)),
            ST_LITERAL("Failed to create SRV heap"));
    fSrvIncrement = fD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // 1x1 opaque-white fallback texture for spans with no (or unsupported) texture.
    D3D12_HEAP_PROPERTIES dHeap = {};
    dHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    dHeap.CreationNodeMask = 1;
    dHeap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = 1; td.Height = 1; td.DepthOrArraySize = 1; td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    DX_FAIL(fD3DDevice->CreateCommittedResource(&dHeap, D3D12_HEAP_FLAG_NONE, &td,
                                                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                IID_PPV_ARGS(&fWhiteTexture)),
            ST_LITERAL("Failed to create white texture"));

    UINT64 total = 0; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT numRows; UINT64 rowSize;
    fD3DDevice->GetCopyableFootprints(&td, 0, 1, 0, &fp, &numRows, &rowSize, &total);

    ComPtr<ID3D12Resource> staging;
    if (!ICreateUploadBuffer((uint32_t)total, staging))
        return false;

    uint8_t* p = nullptr;
    D3D12_RANGE noRead = { 0, 0 };
    if (FAILED(staging->Map(0, &noRead, reinterpret_cast<void**>(&p))))
        return false;
    const uint32_t whitePixel = 0xFFFFFFFFu;
    memcpy(p + fp.Offset, &whitePixel, sizeof(whitePixel));
    staging->Unmap(0, nullptr);

    // One-time upload using the (currently closed) command list.
    fCmdList->Reset(fCmdAllocators[fFrameIndex].Get(), nullptr);

    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = fWhiteTexture.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = staging.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint = fp;
    fCmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = fWhiteTexture.Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    fCmdList->ResourceBarrier(1, &barrier);

    fCmdList->Close();
    ID3D12CommandList* lists[] = { fCmdList.Get() };
    fCmdQueue->ExecuteCommandLists(1, lists);
    WaitForGPU();   // staging buffer can be freed after this returns

    fWhiteSrvSlot = IAllocSrvSlot();
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = 1;
    fD3DDevice->CreateShaderResourceView(fWhiteTexture.Get(), &sv, ISrvCpuHandle(fWhiteSrvSlot));

    return true;
}

void plDX12Device::SetupTextureRef(plBitmap* img, TextureRef* tRef)
{
    tRef->fOwner = img;

    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    if (img->IsCompressed()) {
        switch (img->fDirectXInfo.fCompressionType) {
            case plBitmap::DirectXInfo::kDXT1: fmt = DXGI_FORMAT_BC1_UNORM; break;
            case plBitmap::DirectXInfo::kDXT5: fmt = DXGI_FORMAT_BC3_UNORM; break;
            default: break;
        }
    } else {
        switch (img->fUncompressedInfo.fType) {
            case plBitmap::UncompressedInfo::kRGB8888: fmt = DXGI_FORMAT_B8G8R8A8_UNORM; break;
            default: break;  // 4444/1555/intensity: unsupported for now -> white
        }
    }
    tRef->fFormat = fmt;

    tRef->SetDirty(true);
    img->SetDeviceRef(tRef);
    hsRefCnt_SafeUnRef(tRef);
}

void plDX12Device::MakeTextureRef(TextureRef* tRef, plMipmap* img)
{
    // Recording the upload copy needs an open command list (we're mid-frame in
    // RenderSpans). Unsupported formats stay on the white fallback.
    if (!fRecording)
        return;
    if (tRef->fFormat == DXGI_FORMAT_UNKNOWN) {
        tRef->SetDirty(false);
        return;
    }

    const uint32_t w = img->GetWidth();
    const uint32_t h = img->GetHeight();
    if (!w || !h) {
        tRef->SetDirty(false);
        return;
    }

    // Validate the source level-0 data BEFORE allocating any GPU resources, so a
    // missing/short image can't over-read in the copy below (was an actual crash).
    img->SetCurrLevel(0);
    const uint8_t* srcData = reinterpret_cast<const uint8_t*>(img->GetImage());
    const uint32_t srcLevelSize = img->GetLevelSize(0);
    if (!srcData || !srcLevelSize) {
        // Leave fTexture unset -> span falls back to the white texture.
        tRef->SetDirty(false);
        return;
    }

    D3D12_HEAP_PROPERTIES dHeap = {};
    dHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    dHeap.CreationNodeMask = 1;
    dHeap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = w; td.Height = h; td.DepthOrArraySize = 1; td.MipLevels = 1;
    td.Format = tRef->fFormat;
    td.SampleDesc.Count = 1;
    td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    if (FAILED(fD3DDevice->CreateCommittedResource(&dHeap, D3D12_HEAP_FLAG_NONE, &td,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(&tRef->fTexture))))
        return;

    UINT64 total = 0; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT numRows; UINT64 rowSize;
    fD3DDevice->GetCopyableFootprints(&td, 0, 1, 0, &fp, &numRows, &rowSize, &total);

    ComPtr<ID3D12Resource> staging;
    if (!ICreateUploadBuffer((uint32_t)total, staging))
        return;

    uint8_t* dst = nullptr;
    D3D12_RANGE noRead = { 0, 0 };
    if (FAILED(staging->Map(0, &noRead, reinterpret_cast<void**>(&dst))))
        return;

    // Copy row (or block-row) at a time into the aligned staging pitch, clamped
    // to the actual source size so a pitch/format mismatch can't over-read.
    for (UINT r = 0; r < numRows; ++r) {
        const SIZE_T srcOff = SIZE_T(r) * size_t(rowSize);
        if (srcOff + size_t(rowSize) > srcLevelSize)
            break;
        memcpy(dst + fp.Offset + SIZE_T(r) * fp.Footprint.RowPitch,
               srcData + srcOff, size_t(rowSize));
    }
    staging->Unmap(0, nullptr);

    D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
    dstLoc.pResource = tRef->fTexture.Get();
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstLoc.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
    srcLoc.pResource = staging.Get();
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    srcLoc.PlacedFootprint = fp;
    fCmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = tRef->fTexture.Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    fCmdList->ResourceBarrier(1, &barrier);

    // Staging buffer must outlive the GPU copy; freed after this frame's WaitForGPU.
    fPendingUploads.push_back(staging);

    if (tRef->fSrvSlot == plDX12TextureRef::kInvalidSlot)
        tRef->fSrvSlot = IAllocSrvSlot();
    if (tRef->fSrvSlot != plDX12TextureRef::kInvalidSlot) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Format = tRef->fFormat;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = 1;
        fD3DDevice->CreateShaderResourceView(tRef->fTexture.Get(), &sv, ISrvCpuHandle(tRef->fSrvSlot));
    }

    tRef->SetDirty(false);
}

D3D12_GPU_DESCRIPTOR_HANDLE plDX12Device::GetTextureGpuHandle(const TextureRef* tRef) const
{
    if (!fSrvHeap)
        return D3D12_GPU_DESCRIPTOR_HANDLE{ 0 };

    uint32_t slot = (tRef && tRef->fSrvSlot != plDX12TextureRef::kInvalidSlot)
                        ? tRef->fSrvSlot : fWhiteSrvSlot;
    if (slot == plDX12TextureRef::kInvalidSlot)
        return D3D12_GPU_DESCRIPTOR_HANDLE{ 0 };

    return ISrvGpuHandle(slot);
}

void plDX12Device::BeginFrame()
{
    if (!fInited || fRecording)
        return;

    fCmdAllocators[fFrameIndex]->Reset();
    fCmdList->Reset(fCmdAllocators[fFrameIndex].Get(), nullptr);

    // Transition the current back buffer: PRESENT -> RENDER_TARGET.
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type  = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource   = fBackBuffers[fFrameIndex].Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    fCmdList->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = fRtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvHandle.ptr += SIZE_T(fFrameIndex) * fRtvDescriptorSize;

    if (fDepthBuffer) {
        D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = fDsvHeap->GetCPUDescriptorHandleForHeapStart();
        fCmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);
        fCmdList->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    } else {
        fCmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
    }

    // Initial clear so the frame always has defined contents.
    fCmdList->ClearRenderTargetView(rtvHandle, fClearColor, 0, nullptr);

    // Default viewport/scissor for the whole frame (world draws rely on this).
    D3D12_VIEWPORT viewport = { 0.0f, 0.0f, float(fWidth), float(fHeight), 0.0f, 1.0f };
    D3D12_RECT scissor = { 0, 0, LONG(fWidth), LONG(fHeight) };
    fCmdList->RSSetViewports(1, &viewport);
    fCmdList->RSSetScissorRects(1, &scissor);

    fRecording = true;
}

void plDX12Device::Clear(const float color[4])
{
    if (!fInited)
        return;

    if (color) {
        fClearColor[0] = color[0];
        fClearColor[1] = color[1];
        fClearColor[2] = color[2];
        fClearColor[3] = color[3];
    }

    // Clears can only be recorded inside an open frame. When called outside one
    // (e.g. plClient sets the clear color during pipeline setup), just remember
    // the color; the next BeginFrame() will apply it.
    if (!fRecording)
        return;

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = fRtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvHandle.ptr += SIZE_T(fFrameIndex) * fRtvDescriptorSize;
    fCmdList->ClearRenderTargetView(rtvHandle, fClearColor, 0, nullptr);
}

void plDX12Device::EndFrame()
{
    if (!fInited || !fRecording)
        return;

    // Transition back to present.
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type  = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource   = fBackBuffers[fFrameIndex].Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    fCmdList->ResourceBarrier(1, &barrier);

    fCmdList->Close();
    fRecording = false;

    ID3D12CommandList* lists[] = { fCmdList.Get() };
    fCmdQueue->ExecuteCommandLists(_countof(lists), lists);

    fSwapChain->Present(fVSync ? 1 : 0, 0);

    // Simple (non-pipelined) sync: wait for the GPU before reusing resources.
    WaitForGPU();

    // GPU is idle now, so this frame's texture-upload staging buffers are safe to free.
    fPendingUploads.clear();

    fFrameIndex = fSwapChain->GetCurrentBackBufferIndex();
}

void plDX12Device::WaitForGPU()
{
    if (!fCmdQueue || !fFence)
        return;

    // Signal a fresh, strictly-increasing value and block until the GPU reaches
    // it. This guarantees all submitted work (incl. texture-upload copies) is
    // complete before we free any staging resources.
    const UINT64 fenceToWaitFor = ++fFenceValue;
    if (FAILED(fCmdQueue->Signal(fFence.Get(), fenceToWaitFor)))
        return;

    if (fFence->GetCompletedValue() < fenceToWaitFor) {
        fFence->SetEventOnCompletion(fenceToWaitFor, fFenceEvent);
        WaitForSingleObject(fFenceEvent, INFINITE);
    }
}

void plDX12Device::Resize(uint32_t width, uint32_t height)
{
    if (!fInited || width == 0 || height == 0)
        return;
    if (width == fWidth && height == fHeight)
        return;

    WaitForGPU();

    for (UINT i = 0; i < kNumFrames; ++i)
        fBackBuffers[i].Reset();

    fWidth  = width;
    fHeight = height;

    DXGI_SWAP_CHAIN_DESC desc = {};
    fSwapChain->GetDesc(&desc);
    fSwapChain->ResizeBuffers(kNumFrames, fWidth, fHeight, desc.BufferDesc.Format, desc.Flags);

    fFrameIndex = fSwapChain->GetCurrentBackBufferIndex();
    ICreateSwapChainResources();
    ICreateDepthBuffer();
}

void plDX12Device::Shutdown()
{
    const bool wasInited = fInited;

    if (fInited)
        WaitForGPU();

    if (fFenceEvent) {
        CloseHandle(fFenceEvent);
        fFenceEvent = nullptr;
    }

    // Release world geometry pass resources.
    for (int i = 0; i < kNumDX12WorldBlends; ++i)
        fWorldPSO[i].Reset();
    fWorldRootSig.Reset();
    fWorldReady = false;

    // Release texture support.
    fPendingUploads.clear();
    fWhiteTexture.Reset();
    fSrvHeap.Reset();

    fCmdList.Reset();
    for (UINT i = 0; i < kNumFrames; ++i) {
        fCmdAllocators[i].Reset();
        fBackBuffers[i].Reset();
    }
    fFence.Reset();
    fDepthBuffer.Reset();
    fDsvHeap.Reset();
    fRtvHeap.Reset();
    fSwapChain.Reset();
    fCmdQueue.Reset();
    fD3DDevice.Reset();
    fFactory.Reset();

    fInited = false;

#ifndef PLASMA_EXTERNAL_RELEASE
    // Now that we've dropped every object we own, ask DXGI to report anything
    // still alive. With IGNORE_INTERNAL a clean shutdown reports nothing;
    // anything listed is a leak we introduced. Output goes to the attached
    // debugger / DebugView and requires the "Graphics Tools" optional feature.
    if (wasInited) {
        // Bracket markers so it's clear in DebugView whether this path ran:
        // any "Live ID3D12*/IDXGI*" lines between the two markers are real leaks;
        // no lines between them means a clean shutdown.
        OutputDebugStringW(L"[plDX12Device] ---- BEGIN live-object report (clean == nothing listed) ----\n");
        ComPtr<IDXGIDebug1> dxgiDebug;
        if (SUCCEEDED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&dxgiDebug)))) {
            dxgiDebug->ReportLiveObjects(DXGI_DEBUG_ALL, DXGI_DEBUG_RLO_ALL);
        } else {
            OutputDebugStringW(L"[plDX12Device] DXGIGetDebugInterface1 failed (Graphics Tools missing?)\n");
        }
        OutputDebugStringW(L"[plDX12Device] ---- END live-object report ----\n");
    }
#endif
}

// ===========================================================================
// Phase 1: geometry buffer management
// ===========================================================================

bool plDX12Device::ICreateUploadBuffer(uint32_t size, ComPtr<ID3D12Resource>& outResource)
{
    if (!fD3DDevice || size == 0)
        return false;

    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
    heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    heapProps.CreationNodeMask = 1;
    heapProps.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC resDesc = {};
    resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    resDesc.Width = size;
    resDesc.Height = 1;
    resDesc.DepthOrArraySize = 1;
    resDesc.MipLevels = 1;
    resDesc.Format = DXGI_FORMAT_UNKNOWN;
    resDesc.SampleDesc.Count = 1;
    resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    resDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

    return SUCCEEDED(fD3DDevice->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE,
                                                         &resDesc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                         nullptr, IID_PPV_ARGS(&outResource)));
}

uint32_t plDX12Device::IGetBufferFormatSize(uint8_t format)
{
    // Position + normal (6 floats) and two packed colors (diffuse + specular).
    uint32_t size = sizeof(float) * 6 + sizeof(uint32_t) * 2;

    switch (format & plGBufferGroup::kSkinWeightMask) {
        case plGBufferGroup::kSkinNoWeights:
            break;
        case plGBufferGroup::kSkin1Weight:
            size += sizeof(float);
            break;
        default:
            hsAssert(false, "Invalid skin weight value in IGetBufferFormatSize()");
            break;
    }

    size += sizeof(float) * 3 * plGBufferGroup::CalcNumUVs(format);
    return size;
}

void plDX12Device::SetupVertexBufferRef(plGBufferGroup* owner, uint32_t idx, VertexBufferRef* vRef)
{
    uint8_t format = owner->GetVertexFormat();

    if (format & plGBufferGroup::kSkinIndices) {
        format &= ~(plGBufferGroup::kSkinWeightMask | plGBufferGroup::kSkinIndices);
        format |= plGBufferGroup::kSkinNoWeights;
        vRef->SetSkinned(true);
        vRef->SetVolatile(true);
    }

    uint32_t vertSize = IGetBufferFormatSize(format);
    uint32_t numVerts = owner->GetVertBufferCount(idx);

    vRef->fOwner = owner;
    vRef->fCount = numVerts;
    vRef->fVertexSize = vertSize;
    vRef->fFormat = format;
    vRef->fRefTime = 0;

    vRef->SetDirty(true);
    vRef->SetRebuiltSinceUsed(true);
    vRef->fData = nullptr;

    vRef->SetVolatile(vRef->Volatile() || owner->AreVertsVolatile());
    vRef->fIndex = idx;

    owner->SetVertexBufferRef(idx, vRef);
    hsRefCnt_SafeUnRef(vRef);
}

void plDX12Device::CheckStaticVertexBuffer(VertexBufferRef* vRef, plGBufferGroup* owner, uint32_t idx)
{
    hsAssert(!vRef->Volatile(), "Creating a managed vertex buffer for a volatile buffer ref");

    if (!vRef->fBuffer) {
        FillVertexBufferRef(vRef, owner, idx);

        // We have a GPU copy now; let the group drop its system-memory copy.
        owner->PurgeVertBuffer(idx);
    }
}

void plDX12Device::FillVertexBufferRef(VertexBufferRef* ref, plGBufferGroup* group, uint32_t idx)
{
    const uint32_t vertSize  = ref->fVertexSize;
    const uint32_t vertStart = group->GetVertBufferStart(idx) * vertSize;
    const uint32_t size      = group->GetVertBufferEnd(idx) * vertSize - vertStart;

    if (!size)
        return;

    if (!ICreateUploadBuffer(size, ref->fBuffer))
        return;

    uint8_t* buffer = nullptr;
    D3D12_RANGE noRead = { 0, 0 };
    if (FAILED(ref->fBuffer->Map(0, &noRead, reinterpret_cast<void**>(&buffer))))
        return;

    if (ref->fData) {
        memcpy(buffer, ref->fData + vertStart, size);
    } else {
        hsAssert(0 == vertStart, "Offsets on non-interleaved data not supported");
        hsAssert(group->GetVertBufferCount(idx) * vertSize == size,
                 "Trailing dead space on non-interleaved data not supported");

        uint8_t* ptr = buffer;

        const uint32_t        vertSmallSize = group->GetVertexLiteStride() - sizeof(hsPoint3) * 2;
        uint8_t*              srcVPtr = group->GetVertBufferData(idx);
        plGBufferColor* const srcCPtr = group->GetColorBufferData(idx);

        const size_t numCells = group->GetNumCells(idx);
        for (size_t i = 0; i < numCells; i++) {
            plGBufferCell* cell = group->GetCell(idx, i);

            if (cell->fColorStart == uint32_t(-1)) {
                // Interleaved: straight copy.
                memcpy(ptr, srcVPtr + cell->fVtxStart, cell->fLength * vertSize);
                ptr += cell->fLength * vertSize;
            } else {
                // Separated: interleave position/normal, colors, then UVWs.
                uint8_t*        tempVPtr = srcVPtr + cell->fVtxStart;
                plGBufferColor* tempCPtr = srcCPtr + cell->fColorStart;
                for (uint32_t j = 0; j < cell->fLength; j++) {
                    memcpy(ptr, tempVPtr, sizeof(hsPoint3) * 2);
                    ptr += sizeof(hsPoint3) * 2;
                    tempVPtr += sizeof(hsPoint3) * 2;

                    memcpy(ptr, &tempCPtr->fDiffuse, sizeof(uint32_t));
                    ptr += sizeof(uint32_t);
                    memcpy(ptr, &tempCPtr->fSpecular, sizeof(uint32_t));
                    ptr += sizeof(uint32_t);

                    memcpy(ptr, tempVPtr, vertSmallSize);
                    ptr += vertSmallSize;
                    tempVPtr += vertSmallSize;
                    tempCPtr++;
                }
            }
        }

        hsAssert(size_t(ptr - buffer) == size, "Didn't fill the vertex buffer?");
    }

    ref->fBuffer->Unmap(0, nullptr);

    ref->fView.BufferLocation = ref->fBuffer->GetGPUVirtualAddress();
    ref->fView.SizeInBytes    = size;
    ref->fView.StrideInBytes  = vertSize;

    ref->SetRebuiltSinceUsed(true);
    ref->SetDirty(false);
}

void plDX12Device::SetupIndexBufferRef(plGBufferGroup* owner, uint32_t idx, IndexBufferRef* iRef)
{
    uint32_t numIndices = owner->GetIndexBufferCount(idx);

    iRef->fCount = numIndices;
    iRef->fOwner = owner;
    iRef->fIndex = idx;
    iRef->fRefTime = 0;

    iRef->SetDirty(true);
    iRef->SetRebuiltSinceUsed(true);

    owner->SetIndexBufferRef(idx, iRef);
    hsRefCnt_SafeUnRef(iRef);

    iRef->SetVolatile(owner->AreIdxVolatile());
}

void plDX12Device::CheckIndexBuffer(IndexBufferRef* iRef)
{
    if (!iRef->fBuffer && iRef->fCount) {
        iRef->SetVolatile(false);
        iRef->SetDirty(true);
        iRef->SetRebuiltSinceUsed(true);
    }
}

void plDX12Device::FillIndexBufferRef(IndexBufferRef* iRef, plGBufferGroup* owner, uint32_t idx)
{
    const uint32_t startIdx = owner->GetIndexBufferStart(idx);
    const uint32_t fullSize = owner->GetIndexBufferCount(idx) * sizeof(uint16_t);
    const uint32_t size     = (owner->GetIndexBufferEnd(idx) - startIdx) * sizeof(uint16_t);

    if (!size)
        return;

    if (!iRef->fBuffer || iRef->fBufferSize < fullSize) {
        if (!ICreateUploadBuffer(fullSize, iRef->fBuffer))
            return;
        iRef->fBufferSize = fullSize;
    }

    uint16_t* dst = nullptr;
    D3D12_RANGE noRead = { 0, 0 };
    if (FAILED(iRef->fBuffer->Map(0, &noRead, reinterpret_cast<void**>(&dst))))
        return;

    memcpy(dst + startIdx, owner->GetIndexBufferData(idx) + startIdx, size);
    iRef->fBuffer->Unmap(0, nullptr);

    iRef->fView.BufferLocation = iRef->fBuffer->GetGPUVirtualAddress();
    iRef->fView.SizeInBytes    = fullSize;
    iRef->fView.Format         = DXGI_FORMAT_R16_UINT;

    iRef->SetDirty(false);
}

// ---------------------------------------------------------------------------
// Matrix hooks - stubs until we start submitting real geometry.
// ---------------------------------------------------------------------------
void plDX12Device::SetRenderTarget(plRenderTarget* target) {}
void plDX12Device::SetViewport() {}
void plDX12Device::SetProjectionMatrix(const hsMatrix44& src) {}
void plDX12Device::SetWorldToCameraMatrix(const hsMatrix44& src) {}
void plDX12Device::SetLocalToWorldMatrix(const hsMatrix44& src) {}
