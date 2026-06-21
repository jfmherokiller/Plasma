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

#include <string_theory/format>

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
      fRecording(false)
{
    for (UINT i = 0; i < kNumFrames; ++i)
        fFenceValues[i] = 0;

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
    fFenceValues[fFrameIndex] = 1;
    fFenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (fFenceEvent == nullptr) {
        fErrorMsg = ST_LITERAL("Failed to create fence event");
        return false;
    }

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
    fCmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);

    // Initial clear so the frame always has defined contents.
    fCmdList->ClearRenderTargetView(rtvHandle, fClearColor, 0, nullptr);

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

    fFrameIndex = fSwapChain->GetCurrentBackBufferIndex();
}

void plDX12Device::WaitForGPU()
{
    if (!fCmdQueue || !fFence)
        return;

    const UINT64 fenceToWaitFor = fFenceValues[fFrameIndex];
    if (FAILED(fCmdQueue->Signal(fFence.Get(), fenceToWaitFor)))
        return;

    if (fFence->GetCompletedValue() < fenceToWaitFor) {
        fFence->SetEventOnCompletion(fenceToWaitFor, fFenceEvent);
        WaitForSingleObject(fFenceEvent, INFINITE);
    }

    fFenceValues[fFrameIndex] = fenceToWaitFor + 1;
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

    fCmdList.Reset();
    for (UINT i = 0; i < kNumFrames; ++i) {
        fCmdAllocators[i].Reset();
        fBackBuffers[i].Reset();
    }
    fFence.Reset();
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

// ---------------------------------------------------------------------------
// Matrix hooks - stubs until we start submitting real geometry.
// ---------------------------------------------------------------------------
void plDX12Device::SetRenderTarget(plRenderTarget* target) {}
void plDX12Device::SetViewport() {}
void plDX12Device::SetProjectionMatrix(const hsMatrix44& src) {}
void plDX12Device::SetWorldToCameraMatrix(const hsMatrix44& src) {}
void plDX12Device::SetLocalToWorldMatrix(const hsMatrix44& src) {}
