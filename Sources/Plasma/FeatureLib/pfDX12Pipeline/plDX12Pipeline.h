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
#ifndef _plDX12Pipeline_inc_
#define _plDX12Pipeline_inc_

#include "plDX12Device.h"
#include "plPipeline/pl3DPipeline.h"
#include "plPipeline/hsG3DDeviceSelector.h"

/**
 * Registers the DX12 backend with the device selector so it shows up as a
 * selectable renderer. Constructed once as a static member of plDX12Pipeline.
 */
class plDX12Enumerate
{
public:
    plDX12Enumerate() {
        hsG3DDeviceSelector::AddDeviceEnumerator(&plDX12Enumerate::Enumerate);
    }

private:
    static void Enumerate(std::vector<hsG3DDeviceRecord>& records, hsDisplayHndl display);
};

/**
 * Direct3D 12 implementation of the Plasma pipeline.
 *
 * This is a skeleton: it stands up a device + swapchain and clears/presents
 * each frame, but does not yet draw scene geometry. Every pure-virtual method
 * of plPipeline is implemented here (mostly as no-ops) so the class is
 * concrete and the client can select it. Flesh these out incrementally to
 * build toward a full renderer (and eventually DXR/RTX).
 */
class plDX12Pipeline : public pl3DPipeline<plDX12Device>
{
    friend class plDX12PlateManager;

public:
    plDX12Pipeline(hsDisplayHndl display, hsWindowHndl window, const hsG3DDeviceModeRecord* devMode);
    virtual ~plDX12Pipeline();

    CLASSNAME_REGISTER(plDX12Pipeline);
    GETINTERFACE_ANY(plDX12Pipeline, plPipeline);

    /* All of these virtual methods are not implemented by pl3DPipeline and
     * need to be re-implemented here!
     */

    /*** VIRTUAL METHODS ***/
    bool PreRender(plDrawable* drawable, std::vector<int16_t>& visList, plVisMgr* visMgr=nullptr) override;
    bool PrepForRender(plDrawable* drawable, std::vector<int16_t>& visList, plVisMgr* visMgr=nullptr) override;
    void Render(plDrawable* d, const std::vector<int16_t>& visList) override;
    plTextFont* MakeTextFont(ST::string face, uint16_t size) override;
    void CheckVertexBufferRef(plGBufferGroup* owner, uint32_t idx) override;
    void CheckIndexBufferRef(plGBufferGroup* owner, uint32_t idx) override;
    bool OpenAccess(plAccessSpan& dst, plDrawableSpans* d, const plVertexSpan* span, bool readOnly) override;
    bool CloseAccess(plAccessSpan& acc) override;
    void CheckTextureRef(plLayerInterface* lay) override;
    void PushRenderRequest(plRenderRequest* req) override;
    void PopRenderRequest(plRenderRequest* req) override;
    void ClearRenderTarget(plDrawable* d) override;
    void ClearRenderTarget(const hsColorRGBA* col = nullptr, const float* depth = nullptr) override;
    hsGDeviceRef* MakeRenderTargetRef(plRenderTarget* owner) override;
    void PushRenderTarget(plRenderTarget* target) override;
    plRenderTarget* PopRenderTarget() override;
    bool BeginRender() override;
    bool EndRender() override;
    void RenderScreenElements() override;
    bool IsFullScreen() const override;
    uint32_t ColorDepth() const override;
    void Resize(uint32_t width, uint32_t height) override;
    bool CheckResources() override;
    void LoadResources() override;
    void SetZBiasScale(float scale) override;
    float GetZBiasScale() const override;
    // NOTE: SetWorldToCamera / RefreshScreenMatrices are intentionally NOT
    // overridden here -- the pl3DPipeline base template implementations update
    // fView (the camera/projection transforms RenderSpans reads each frame).
    // Earlier empty stubs shadowed them, which froze the camera (no movement).
    void SubmitClothingOutfit(plClothingOutfit* co) override;
    bool SetGamma(float eR, float eG, float eB) override;
    bool SetGamma(const uint16_t* const tabR, const uint16_t* const tabG, const uint16_t* const tabB) override;
    bool CaptureScreen(plMipmap* dest, bool flipVertical = false, uint16_t desiredWidth = 0, uint16_t desiredHeight = 0) override;
    plMipmap* ExtractMipMap(plRenderTarget* targ) override;
    void GetSupportedDisplayModes(std::vector<plDisplayMode> *res, int ColorDepth = 32 ) override;
    int GetMaxAnisotropicSamples() override;
    int GetMaxAntiAlias(int Width, int Height, int ColorDepth) override;
    void ResetDisplayDevice(int Width, int Height, int ColorDepth, bool Windowed, int NumAASamples, int MaxAnisotropicSamples, bool vSync = false  ) override;
    void RenderSpans(plDrawableSpans* ice, const std::vector<int16_t>& visList) override;

private:
    bool fInSceneRender;

    static plDX12Enumerate enumerator;
};

#endif // _plDX12Pipeline_inc_
