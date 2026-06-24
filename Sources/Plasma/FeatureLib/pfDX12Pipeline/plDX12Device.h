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
#include <vector>

#include "hsMatrix44.h"
#include "plDX12BufferRefs.h"

class plDX12Pipeline;
class plRenderTarget;
class plGBufferGroup;
class plBitmap;
class plMipmap;

// Blend modes the world pass supports (one PSO variant each). Derived from a
// span's material layer blend flags in plDX12Pipeline::RenderSpans.
enum plDX12WorldBlend {
    kDX12BlendOpaque = 0,   // no blending, depth write on
    kDX12BlendAlpha,        // src.a, 1-src.a   (standard transparency)
    kDX12BlendAdd,          // src.a, 1          (additive / glow)
    kDX12BlendMult,         // dst,   0          (modulate)
    kNumDX12WorldBlends
};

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

    // Depth/stencil buffer (single shared depth target)
    ComPtrHeap          fDsvHeap;
    ComPtrResource      fDepthBuffer;

    // Command recording (one allocator per frame so we don't reset in flight)
    ComPtrAllocator     fCmdAllocators[kNumFrames];
    ComPtrGfxCmdList    fCmdList;

    // Synchronization (single monotonic fence value; we fully stall each frame)
    ComPtrFence         fFence;
    UINT64              fFenceValue;
    HANDLE              fFenceEvent;

    UINT                fFrameIndex;
    HWND                fWindow;
    uint32_t            fWidth;
    uint32_t            fHeight;
    bool                fVSync;
    float               fClearColor[4];
    bool                fInited;
    bool                fRecording;     // true between BeginFrame() and EndFrame()

    // --- World geometry pass: one root sig (MVP + material-color root constants
    //     + SRV table) and one PSO per blend mode. Position is always at offset 0
    //     and diffuse at offset 24 for static verts, so a single input layout
    //     covers every vertex format. ---
    Microsoft::WRL::ComPtr<ID3D12RootSignature> fWorldRootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> fWorldPSO[kNumDX12WorldBlends];
    bool                                        fWorldReady;

    // --- Texture support (Phase 2): one shader-visible SRV heap (bump-allocated),
    //     a 1x1 white fallback, and a list keeping upload staging buffers alive
    //     until the frame's GPU work completes. ---
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> fSrvHeap;
    UINT                                         fSrvIncrement;
    uint32_t                                     fSrvCapacity;
    uint32_t                                     fSrvNextFree;
    ComPtrResource                               fWhiteTexture;
    uint32_t                                     fWhiteSrvSlot;
    std::vector<ComPtrResource>                  fPendingUploads;

    // --- Raytracing / DXR (Phase 3) capability, probed once at init. ---
    //     kNumFrames-independent; just records what the adapter can do so the
    //     acceleration-structure / RT-pipeline work can gate on it later.
    D3D12_RAYTRACING_TIER                        fRaytracingTier;

public:
    plDX12Device();
    ~plDX12Device();

    plDX12Pipeline* GetPipeline() const { return fPipeline; }
    void            SetPipeline(plDX12Pipeline* pipe) { fPipeline = pipe; }

    bool            IsInited() const { return fInited; }
    bool            IsRecording() const { return fRecording; }
    bool            IsWorldReady() const { return fWorldReady; }
    ID3D12Device*   GetDevice() const { return fD3DDevice.Get(); }

    // --- Raytracing / DXR (Phase 3) ----------------------------------------
    /** True if the adapter supports DXR (Tier 1.0+) — gate BLAS/TLAS + RT PSO on this. */
    bool                  SupportsRaytracing() const { return fRaytracingTier >= D3D12_RAYTRACING_TIER_1_0; }
    D3D12_RAYTRACING_TIER GetRaytracingTier() const { return fRaytracingTier; }

    // --- World geometry pass (Phase 2) -------------------------------------
    /** Bind the world root signature + PSO + triangle-list topology. Call once
     *  before a batch of DrawIndexedSpan() calls. */
    void SetupWorldPass();
    /** Draw one indexed span: push the MVP (16 floats, row-major) as root
     *  constants, bind the texture SRV + buffers, and issue a DrawIndexedInstanced.
     *  @param useVtxColor  1 -> the shader modulates the texture by the per-vertex
     *                      (preshaded / lightmapped) diffuse color; 0 -> by matColor
     *                      (material-lit, e.g. GUI). See plSpan::kLiteMask. */
    void DrawIndexedSpan(const D3D12_VERTEX_BUFFER_VIEW& vb, const D3D12_INDEX_BUFFER_VIEW& ib,
                         const float* mvp, const float* matColor, float useVtxColor,
                         D3D12_GPU_DESCRIPTOR_HANDLE texSrv,
                         int blendMode, uint32_t indexCount, uint32_t startIndex);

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

    // Resource reference types tracked by pl3DPipeline.
    typedef plDX12VertexBufferRef VertexBufferRef;
    typedef plDX12IndexBufferRef  IndexBufferRef;
    typedef plDX12TextureRef      TextureRef;

    // --- Texture management (Phase 2) --------------------------------------
    /** Pick the DXGI format for a bitmap and mark the ref dirty. */
    void SetupTextureRef(plBitmap* img, TextureRef* tRef);
    /** Create the GPU texture, upload level 0, and create its SRV. Records the
     *  upload copy onto the current command list (must be mid-frame). */
    void MakeTextureRef(TextureRef* tRef, plMipmap* img);
    /** GPU descriptor handle for a texture ref's SRV, or the white fallback. */
    D3D12_GPU_DESCRIPTOR_HANDLE GetTextureGpuHandle(const TextureRef* tRef) const;

    // --- Geometry buffer management (Phase 1) -------------------------------
    // Mirrors the DX9/Metal contract used by plPipeline::CheckVertex/IndexBufferRef.

    /** Initialize a fresh vertex buffer ref from its owning group/index. */
    void SetupVertexBufferRef(plGBufferGroup* owner, uint32_t idx, VertexBufferRef* vRef);
    /** Ensure a static (non-volatile) vertex buffer ref has its GPU buffer filled. */
    void CheckStaticVertexBuffer(VertexBufferRef* vRef, plGBufferGroup* owner, uint32_t idx);
    /** Allocate + upload the GPU vertex buffer (interleaving cells as needed). */
    void FillVertexBufferRef(VertexBufferRef* ref, plGBufferGroup* group, uint32_t idx);

    /** Initialize a fresh index buffer ref from its owning group/index. */
    void SetupIndexBufferRef(plGBufferGroup* owner, uint32_t idx, IndexBufferRef* iRef);
    /** Mark the index ref dirty so it gets (re)filled. */
    void CheckIndexBuffer(IndexBufferRef* iRef);
    /** Allocate + upload the GPU index buffer. */
    void FillIndexBufferRef(IndexBufferRef* iRef, plGBufferGroup* owner, uint32_t idx);

    /** Vertex stride in bytes for a given plGBufferGroup vertex format. */
    static uint32_t IGetBufferFormatSize(uint8_t format);

    ST::string GetErrorString() const { return fErrorMsg; }

private:
    /** Block until the GPU has finished all submitted work. */
    void WaitForGPU();

    /** Find the first hardware adapter that supports D3D12. */
    bool IGetHardwareAdapter(IDXGIFactory4* factory, IDXGIAdapter1** outAdapter);

    bool ICreateSwapChainResources();

    /** Create (or recreate) the depth/stencil buffer + DSV at the current size. */
    bool ICreateDepthBuffer();

    /** Create a CPU-writable upload-heap buffer of the given size. For Phase 1
     *  we bind these directly as vertex/index buffers (simple, correct; not
     *  the fastest). A later pass can move static data to default-heap VRAM. */
    bool ICreateUploadBuffer(uint32_t size, Microsoft::WRL::ComPtr<ID3D12Resource>& outResource);

    /** Build the world root signature + PSO used to draw scene geometry. */
    bool ICreateWorldPipeline();

    /** Create the shader-visible SRV heap + 1x1 white fallback texture. */
    bool ICreateTextureSupport();
    /** Bump-allocate an SRV slot; returns plDX12TextureRef::kInvalidSlot if full. */
    uint32_t IAllocSrvSlot();
    D3D12_CPU_DESCRIPTOR_HANDLE ISrvCpuHandle(uint32_t slot) const;
    D3D12_GPU_DESCRIPTOR_HANDLE ISrvGpuHandle(uint32_t slot) const;
};

#endif // _plDX12Device_h_
