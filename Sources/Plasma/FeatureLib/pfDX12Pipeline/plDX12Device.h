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
#ifndef _plDX12Device_h_
#define _plDX12Device_h_

#include "HeadSpin.h"
#include "hsWindows.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <string_theory/string>

#include "hsMatrix44.h"

class plDX12Pipeline;
class plRenderTarget;

/**
 * Low-level Direct3D 12 device wrapper for the Plasma DX12 pipeline.
 *
 * This is intentionally minimal: it stands up a D3D12 device, a direct command
 * queue, a flip-model swapchain and the synchronization primitives needed to
 * clear and present a frame. It is the foundation that the rest of the
 * rendering backend (buffers, textures, shaders, RTX/DXR acceleration
 * structures) gets built on top of.
 */
class plDX12Device
{
public:
    /** Number of swapchain back buffers (double-buffered). */
    static const UINT kNumFrames = 2;

    using ComPtrDevice       = Microsoft::WRL::ComPtr<ID3D12Device>;
    using ComPtrQueue        = Microsoft::WRL::ComPtr<ID3D12CommandQueue>;
    using ComPtrSwapChain    = Microsoft::WRL::ComPtr<IDXGISwapChain3>;
    using ComPtrHeap         = Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>;
    using ComPtrResource     = Microsoft::WRL::ComPtr<ID3D12Resource>;
    using ComPtrAllocator    = Microsoft::WRL::ComPtr<ID3D12CommandAllocator>;
    using ComPtrGfxCmdList    = Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>;
    using ComPtrFence        = Microsoft::WRL::ComPtr<ID3D12Fence>;

protected:
    ST::string          fErrorMsg;
    plDX12Pipeline*     fPipeline;

    // Core objects
    Microsoft::WRL::ComPtr<IDXGIFactory4> fFactory;
    ComPtrDevice        fD3DDevice;
    ComPtrQueue         fCmdQueue;
    ComPtrSwapChain     fSwapChain;

    // Render target views (one per back buffer)
    ComPtrHeap          fRtvHeap;
    UINT                fRtvDescriptorSize;
    ComPtrResource      fBackBuffers[kNumFrames];

    // Command recording (one allocator per frame so we don't reset in flight)
    ComPtrAllocator     fCmdAllocators[kNumFrames];
    ComPtrGfxCmdList    fCmdList;

    // Synchronization
    ComPtrFence         fFence;
    UINT64              fFenceValues[kNumFrames];
    HANDLE              fFenceEvent;

    UINT                fFrameIndex;
    HWND                fWindow;
    uint32_t            fWidth;
    uint32_t            fHeight;
    bool                fVSync;
    float               fClearColor[4];
    bool                fInited;
    bool                fRecording;     // true between BeginFrame() and EndFrame()

public:
    plDX12Device();
    ~plDX12Device();

    plDX12Pipeline* GetPipeline() const { return fPipeline; }
    void            SetPipeline(plDX12Pipeline* pipe) { fPipeline = pipe; }

    bool            IsInited() const { return fInited; }
    ID3D12Device*   GetDevice() const { return fD3DDevice.Get(); }

    /**
     * Create the D3D12 device, command queue, swapchain and per-frame
     * resources for the given window. Returns false (and fills GetErrorString)
     * if anything fails; the pipeline can still run in a degraded/no-op state.
     */
    bool InitDevice(HWND window, uint32_t width, uint32_t height, bool vsync);

    /** Tear everything down, waiting for the GPU to go idle first. */
    void Shutdown();

    /** Begin recording a frame: reset the command list and transition the
     *  current back buffer to a render target. */
    void BeginFrame();

    /** Clear the current back buffer to the given color (defaults to the last
     *  color set). Safe to call multiple times per frame. */
    void Clear(const float color[4] = nullptr);

    /** Finish the frame: transition to present, execute the command list,
     *  present, and wait for the GPU. */
    void EndFrame();

    /** Recreate the swapchain buffers at a new size. */
    void Resize(uint32_t width, uint32_t height);

    void SetClearColor(float r, float g, float b, float a) {
        fClearColor[0] = r; fClearColor[1] = g; fClearColor[2] = b; fClearColor[3] = a;
    }

    // --- Matrix hooks (stubs for now; needed once we draw geometry) ---
    void SetRenderTarget(plRenderTarget* target);
    void SetViewport();
    void SetProjectionMatrix(const hsMatrix44& src);
    void SetWorldToCameraMatrix(const hsMatrix44& src);
    void SetLocalToWorldMatrix(const hsMatrix44& src);

    // Resource reference types tracked by pl3DPipeline. Only ever referenced
    // by pointer in the base template, so forward declarations are enough for
    // now; they'll be fleshed out when we implement buffer/texture uploads.
    struct VertexBufferRef;
    struct IndexBufferRef;
    struct TextureRef;

    ST::string GetErrorString() const { return fErrorMsg; }

private:
    /** Block until the GPU has finished all submitted work. */
    void WaitForGPU();

    /** Find the first hardware adapter that supports D3D12. */
    bool IGetHardwareAdapter(IDXGIFactory4* factory, IDXGIAdapter1** outAdapter);

    bool ICreateSwapChainResources();
};

#endif // _plDX12Device_h_
