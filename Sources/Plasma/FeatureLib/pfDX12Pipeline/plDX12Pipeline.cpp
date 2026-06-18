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

#include "plPipeline/hsWinRef.h"
#include "plStatusLog/plStatusLog.h"
#include "plSurface/hsGMaterial.h"

#include "plDX12Pipeline.h"
#include "plDX12PlateManager.h"

plDX12Enumerate plDX12Pipeline::enumerator;

plDX12Pipeline::plDX12Pipeline(hsDisplayHndl display, hsWindowHndl window, const hsG3DDeviceModeRecord* devMode)
    : pl3DPipeline(devMode),
      fInSceneRender(false)
{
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
    return false;
}

bool plDX12Pipeline::PrepForRender(plDrawable* drawable, std::vector<int16_t>& visList, plVisMgr* visMgr)
{
    return false;
}

void plDX12Pipeline::Render(plDrawable* d, const std::vector<int16_t>& visList)
{}

plTextFont* plDX12Pipeline::MakeTextFont(ST::string face, uint16_t size)
{
    return nullptr;
}

void plDX12Pipeline::CheckVertexBufferRef(plGBufferGroup* owner, uint32_t idx)
{}

void plDX12Pipeline::CheckIndexBufferRef(plGBufferGroup* owner, uint32_t idx)
{}

bool plDX12Pipeline::OpenAccess(plAccessSpan& dst, plDrawableSpans* d, const plVertexSpan* span, bool readOnly)
{
    return false;
}

bool plDX12Pipeline::CloseAccess(plAccessSpan& acc)
{
    return false;
}

void plDX12Pipeline::CheckTextureRef(plLayerInterface* lay)
{}

void plDX12Pipeline::PushRenderRequest(plRenderRequest* req)
{}

void plDX12Pipeline::PopRenderRequest(plRenderRequest* req)
{}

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
{}

plRenderTarget* plDX12Pipeline::PopRenderTarget()
{
    return nullptr;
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

void plDX12Pipeline::SetWorldToCamera(const hsMatrix44& w2c, const hsMatrix44& c2w)
{}

void plDX12Pipeline::RefreshScreenMatrices()
{}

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
{}
