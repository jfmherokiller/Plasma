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
///////////////////////////////////////////////////////////////////////////////
//                                                                           //
//  plDX12Pipeline Class Functions                                           //
//  plPipeline derivative for Direct3D 12                                    //
//                                                                           //
///////////////////////////////////////////////////////////////////////////////

#include "HeadSpin.h"
#include "hsWindows.h"

#include <string_theory/string>

#include "hsColorRGBA.h"

#include "plPipeline/hsWinRef.h"
#include "plStatusLog/plStatusLog.h"
#include "plSurface/hsGMaterial.h"
#include "plSurface/plLayerInterface.h"
#include "hsGMatState.h"
#include "plDrawable/plGBufferGroup.h"
#include "plDrawable/plDrawableSpans.h"
#include "plDrawable/plSpanTypes.h"
#include "plGImage/plMipmap.h"
#include "plScene/plRenderRequest.h"

#include "plDX12Pipeline.h"
#include "plDX12PlateManager.h"

plDX12Enumerate plDX12Pipeline::enumerator;

plDX12Pipeline::plDX12Pipeline(hsDisplayHndl display, hsWindowHndl window, const hsG3DDeviceModeRecord* devMode)
    : pl3DPipeline(devMode),
      fInSceneRender(false)
{
    // NOTE: the base pl3DPipeline ctor initializes fVtxBuffRefList and
    // fIdxBuffRefList but NOT fTextureRefList (latent base bug). It holds
    // garbage until set, so the first texture ref Link() would dereference a
    // bad list head and crash. Null it before anything links.
    fTextureRefList = nullptr;

    fDevice.SetPipeline(this);

    fDevice.SetClearColor(0.f, 0.f, 0.f, 1.f);

    if (!fDevice.InitDevice(reinterpret_cast<HWND>(window), fOrigWidth, fOrigHeight, fVSync)) {
        plStatusLog::AddLineSF("pipeline.log", "DX12: device init failed: {}",
                               fDevice.GetErrorString());
    }

    fPlateMgr = new plDX12PlateManager(this);
}

plDX12Pipeline::~plDX12Pipeline()
{
    delete fPlateMgr;
    fPlateMgr = nullptr;

    fDevice.Shutdown();
}

bool plDX12Pipeline::PreRender(plDrawable* drawable, std::vector<int16_t>& visList, plVisMgr* visMgr)
{
    plDrawableSpans* ds = plDrawableSpans::ConvertNoRef(drawable);
    if (!ds)
        return false;

    if ((ds->GetType() & fView.GetDrawableTypeMask()) == 0)
        return false;

    fView.GetVisibleSpans(ds, visList, visMgr);

    return visList.size() > 0;
}

bool plDX12Pipeline::PrepForRender(plDrawable* drawable, std::vector<int16_t>& visList, plVisMgr* visMgr)
{
    plDrawableSpans* ice = plDrawableSpans::ConvertNoRef(drawable);
    if (!ice)
        return false;

    // TODO (Phase 2+): lighting + face sorting. Untextured first cut skips them.
    return true;
}

void plDX12Pipeline::Render(plDrawable* d, const std::vector<int16_t>& visList)
{
    plDrawableSpans* ds = plDrawableSpans::ConvertNoRef(d);
    if (ds)
        RenderSpans(ds, visList);
}

plTextFont* plDX12Pipeline::MakeTextFont(ST::string face, uint16_t size)
{
    return nullptr;
}

void plDX12Pipeline::CheckVertexBufferRef(plGBufferGroup* owner, uint32_t idx)
{
    // Do we already have a device ref at this index?
    plDX12VertexBufferRef* vRef = static_cast<plDX12VertexBufferRef*>(owner->GetVertexBufferRef(idx));

    if (!vRef) {
        vRef = new plDX12VertexBufferRef();
        fDevice.SetupVertexBufferRef(owner, idx, vRef);
    }

    if (!vRef->IsLinked())
        vRef->Link(&fVtxBuffRefList);

    if (!vRef->Volatile()) {
        // Static geometry: allocate + upload its GPU vertex buffer once.
        fDevice.CheckStaticVertexBuffer(vRef, owner, idx);
        hsAssert(!vRef->IsDirty(), "Non-volatile vertex buffers should never get dirty");
    } else {
        // Volatile/skinned geometry is uploaded per-frame in RenderSpans
        // (Phase 2). For now just ensure the CPU staging copy exists.
        if (!vRef->fData && (vRef->fFormat != owner->GetVertexFormat())) {
            vRef->fData = new uint8_t[vRef->fCount * vRef->fVertexSize];
            // TODO (Phase 2): FillVolatileVertexBufferRef once dynamic VBs land.
        }
    }
}

void plDX12Pipeline::CheckIndexBufferRef(plGBufferGroup* owner, uint32_t idx)
{
    plDX12IndexBufferRef* iRef = static_cast<plDX12IndexBufferRef*>(owner->GetIndexBufferRef(idx));

    if (!iRef) {
        iRef = new plDX12IndexBufferRef();
        fDevice.SetupIndexBufferRef(owner, idx, iRef);
    }

    if (!iRef->IsLinked())
        iRef->Link(&fIdxBuffRefList);

    fDevice.CheckIndexBuffer(iRef);

    if (iRef->IsDirty())
        fDevice.FillIndexBufferRef(iRef, owner, idx);
}

bool plDX12Pipeline::OpenAccess(plAccessSpan& dst, plDrawableSpans* d, const plVertexSpan* span, bool readOnly)
{
    return false;
}

bool plDX12Pipeline::CloseAccess(plAccessSpan& acc)
{
    return false;
}

void plDX12Pipeline::CheckTextureRef(plLayerInterface* lay)
{
    plBitmap* bitmap = lay->GetTexture();
    if (!bitmap)
        return;

    plDX12TextureRef* ref = static_cast<plDX12TextureRef*>(bitmap->GetDeviceRef());
    if (!ref) {
        ref = new plDX12TextureRef();
        fDevice.SetupTextureRef(bitmap, ref);
    }

    if (!ref->IsLinked())
        ref->Link(&fTextureRefList);

    if (ref->IsDirty()) {
        // Only flat 2D mipmaps are handled for now (no cube maps).
        plMipmap* mip = plMipmap::ConvertNoRef(bitmap);
        if (mip)
            fDevice.MakeTextureRef(ref, mip);
    }
}

void plDX12Pipeline::PushRenderRequest(plRenderRequest* req)
{
    // Save the current local-to-world so the request doesn't disturb it.
    hsMatrix44 l2w = fView.GetLocalToWorld();
    hsMatrix44 w2l = fView.GetWorldToLocal();

    fViewStack.push(fView);

    // Adopt the request's camera/projection - this is how GUI dialogs set up
    // their own view. Without it, requests render with a stale/garbage camera.
    SetViewTransform(req->GetViewTransform());

    PushRenderTarget(req->GetRenderTarget());
    fView.fRenderState = req->GetRenderState();

    fView.fRenderRequest = req;
    hsRefCnt_SafeRef(fView.fRenderRequest);

    SetDrawableTypeMask(req->GetDrawableMask());
    SetSubDrawableTypeMask(req->GetSubDrawableMask());

    float depth = req->GetClearDepth();
    fView.SetClear(&req->GetClearColor(), &depth);

    if (req->GetOverrideMat())
        PushOverrideMaterial(req->GetOverrideMat());

    fView.SetWorldToLocal(w2l);
    fView.SetLocalToWorld(l2w);

    RefreshMatrices();

    if (req->GetIgnoreOccluders())
        fView.SetMaxCullNodes(0);
}

void plDX12Pipeline::PopRenderRequest(plRenderRequest* req)
{
    if (req->GetOverrideMat())
        PopOverrideMaterial(nullptr);

    hsRefCnt_SafeUnRef(fView.fRenderRequest);
    fView = fViewStack.top();
    fViewStack.pop();

    PopRenderTarget();
    fView.fXformResetFlags = fView.kResetProjection | fView.kResetCamera;
}

void plDX12Pipeline::ClearRenderTarget(plDrawable* d)
{}

void plDX12Pipeline::ClearRenderTarget(const hsColorRGBA* col, const float* depth)
{
    if (col) {
        const float color[4] = { col->r, col->g, col->b, col->a };
        fDevice.Clear(color);
    } else {
        fDevice.Clear();
    }
}

hsGDeviceRef* plDX12Pipeline::MakeRenderTargetRef(plRenderTarget* owner)
{
    return nullptr;
}

void plDX12Pipeline::PushRenderTarget(plRenderTarget* target)
{
    // Base manages the render-target stack and notifies the device. For now the
    // device only renders to the back buffer (null target); offscreen targets
    // need MakeRenderTargetRef (TODO).
    pl3DPipeline::PushRenderTarget(target);
}

plRenderTarget* plDX12Pipeline::PopRenderTarget()
{
    return pl3DPipeline::PopRenderTarget();
}

bool plDX12Pipeline::BeginRender()
{
    // Returning true tells the client to skip drawing this frame. If the
    // device never came up, bail so we don't touch null D3D objects.
    if (!fDevice.IsInited())
        return true;

    if (!fInSceneRender) {
        fDevice.BeginFrame();
        fInSceneRender = true;
    }

    return false;
}

bool plDX12Pipeline::EndRender()
{
    if (fInSceneRender) {
        fDevice.EndFrame();
        fInSceneRender = false;
    }

    return false;
}

void plDX12Pipeline::RenderScreenElements()
{}

bool plDX12Pipeline::IsFullScreen() const
{
    return !fInitialPipeParams.Windowed;
}

uint32_t plDX12Pipeline::ColorDepth() const
{
    return fColorDepth;
}

void plDX12Pipeline::Resize(uint32_t width, uint32_t height)
{
    fDevice.Resize(width, height);
    fOrigWidth = width;
    fOrigHeight = height;
}

bool plDX12Pipeline::CheckResources()
{
    return false;
}

void plDX12Pipeline::LoadResources()
{}

void plDX12Pipeline::SetZBiasScale(float scale)
{}

float plDX12Pipeline::GetZBiasScale() const
{
    return 0.0f;
}

void plDX12Pipeline::SubmitClothingOutfit(plClothingOutfit* co)
{}

bool plDX12Pipeline::SetGamma(float eR, float eG, float eB)
{
    return false;
}

bool plDX12Pipeline::SetGamma(const uint16_t* const tabR, const uint16_t* const tabG, const uint16_t* const tabB)
{
    return false;
}

bool plDX12Pipeline::CaptureScreen(plMipmap* dest, bool flipVertical, uint16_t desiredWidth, uint16_t desiredHeight)
{
    return false;
}

plMipmap* plDX12Pipeline::ExtractMipMap(plRenderTarget* targ)
{
    return nullptr;
}

void plDX12Pipeline::GetSupportedDisplayModes(std::vector<plDisplayMode> *res, int ColorDepth)
{}

int plDX12Pipeline::GetMaxAnisotropicSamples()
{
    return 0;
}

int plDX12Pipeline::GetMaxAntiAlias(int Width, int Height, int ColorDepth)
{
    return 0;
}

void plDX12Pipeline::ResetDisplayDevice(int Width, int Height, int ColorDepth, bool Windowed, int NumAASamples, int MaxAnisotropicSamples, bool vSync)
{}

void plDX12Pipeline::RenderSpans(plDrawableSpans* ice, const std::vector<int16_t>& visList)
{
    if (!fDevice.IsRecording() || !fDevice.IsWorldReady())
        return;

    const std::vector<plSpan*>& spans = ice->GetSpanArray();

    fDevice.SetupWorldPass();

    // Read the camera transforms straight from the view (the engine sets these
    // up before Render); we combine per-span with the span's local-to-world.
    const hsMatrix44 projToNDC  = IGetCameraToNDC();
    const hsMatrix44 worldToCam = fView.GetWorldToCamera();

    for (int16_t visIdx : visList) {
        plSpan* baseSpan = spans[visIdx];

        // Only indexed (icicle) spans have the vertex/index buffers we draw.
        if (!(baseSpan->fTypeMask & plSpan::kIcicleSpan))
            continue;

        plIcicle* span = static_cast<plIcicle*>(baseSpan);

        plGBufferGroup* group = ice->GetBufferGroup(span->fGroupIdx);
        CheckVertexBufferRef(group, span->fVBufferIdx);
        CheckIndexBufferRef(group, span->fIBufferIdx);

        plDX12VertexBufferRef* vRef =
            static_cast<plDX12VertexBufferRef*>(ice->GetVertexRef(span->fGroupIdx, span->fVBufferIdx));
        plDX12IndexBufferRef* iRef =
            static_cast<plDX12IndexBufferRef*>(ice->GetIndexRef(span->fGroupIdx, span->fIBufferIdx));

        // Skip spans without an uploaded GPU buffer (e.g. volatile/skinned,
        // which aren't handled yet).
        if (!vRef || !iRef || !vRef->fBuffer || !iRef->fBuffer)
            continue;

        // Pick the diffuse SOURCE from the span's lighting method (kLiteMask),
        // mirroring the legacy fixed-function pipeline:
        //   kLiteMaterial      -> material-lit  (GUI/default): modulate by matColor.
        //   kLiteVtxPreshaded  -> vertex-lit    (particles, baked lighting).
        //   kLiteVtxNonPreshaded-> vertex-lit   (runtime-lit / lightmapped age geo).
        // The vertex-lit modes carry their lighting in the per-vertex diffuse, so
        // we tell the shader to use it (useVtxColor=1). Without this, age geometry
        // renders flat/grey because the baked vertex lighting is discarded.
        const uint32_t liteMethod = baseSpan->fProps & plSpan::kLiteMask;
        const bool vtxLit = (liteMethod == plSpan::kLiteVtxPreshaded) ||
                            (liteMethod == plSpan::kLiteVtxNonPreshaded);

        // Resolve the base-layer texture + blend mode for this span's material
        // (first cut: layer 0 only; falls back to a white texture if none).
        plDX12TextureRef* texRef = nullptr;
        int blendMode = kDX12BlendOpaque;
        float matColor[4] = { 1.f, 1.f, 1.f, 1.f };
        hsGMaterial* material = ice->GetMaterial(span->fMaterialIdx);
        if (material && material->GetNumLayers() > 0) {
            plLayerInterface* layer = material->GetLayer(0);
            if (layer) {
                const uint32_t bf = layer->GetBlendFlags();
                if (bf & hsGMatState::kBlendAlpha)
                    blendMode = kDX12BlendAlpha;
                else if (bf & (hsGMatState::kBlendAdd | hsGMatState::kBlendAddColorTimesAlpha))
                    blendMode = kDX12BlendAdd;
                else if (bf & hsGMatState::kBlendMult)
                    blendMode = kDX12BlendMult;

                if (layer->GetTexture()) {
                    CheckTextureRef(layer);
                    texRef = static_cast<plDX12TextureRef*>(layer->GetTexture()->GetDeviceRef());
                }

                // Alpha is always the layer opacity (this is what makes opacity-0
                // panel quads vanish instead of rendering opaque). For vertex-lit
                // spans the shader takes rgb from the vertex diffuse, so matColor.rgb
                // stays white (it only contributes the opacity via alpha). For
                // material-lit untextured spans, take rgb from the material color;
                // textured material spans keep white so the texture shows through.
                matColor[3] = layer->GetOpacity();
                if (!vtxLit && !texRef) {
                    const hsColorRGBA& c = layer->GetPreshadeColor();
                    matColor[0] = c.r;
                    matColor[1] = c.g;
                    matColor[2] = c.b;
                }
            }
        }
        D3D12_GPU_DESCRIPTOR_HANDLE texSrv = fDevice.GetTextureGpuHandle(texRef);

        // MVP = projection * worldToCamera * localToWorld (Plasma M*v convention).
        hsMatrix44 mvp = projToNDC * worldToCam * span->fLocalToWorld;

        fDevice.DrawIndexedSpan(vRef->fView, iRef->fView, &mvp.fMap[0][0], matColor,
                                vtxLit ? 1.f : 0.f, texSrv, blendMode,
                                span->fILength, span->fIPackedIdx);
    }
}
