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

#include "HeadSpin.h"
#include "hsWindows.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <vector>

#include "plDX12Pipeline.h"

using Microsoft::WRL::ComPtr;

static void IFillDeviceRecord(hsG3DDeviceRecord& devRec, IDXGIAdapter1* adapter,
                              const DXGI_ADAPTER_DESC1& desc, hsDisplayHndl display)
{
    devRec.SetG3DDeviceType(hsG3DDeviceSelector::kDevTypeDirectX12);
    devRec.SetG3DHALorHEL(hsG3DDeviceSelector::kHHD3DTnLHalDev);

    devRec.SetDriverName(ST_LITERAL("Direct3D 12"));
    devRec.SetDeviceDesc(ST::string::from_wchar(desc.Description));
    devRec.SetDriverDesc(ST_LITERAL("Direct3D 12 Feature Level 11_0"));
    devRec.SetDriverVersion(ST_LITERAL("12"));

    devRec.SetCap(hsG3DDeviceSelector::kCapsMipmap);
    devRec.SetCap(hsG3DDeviceSelector::kCapsPerspective);
    devRec.SetCap(hsG3DDeviceSelector::kCapsCompressTextures);
    devRec.SetCap(hsG3DDeviceSelector::kCapsDoesSmallTextures);
    devRec.SetCap(hsG3DDeviceSelector::kCapsPixelShader);

    devRec.SetLayersAtOnce(8);

    plDisplayHelper* displayHelper = plDisplayHelper::GetInstance();
    if (displayHelper) {
        for (const auto& mode : displayHelper->GetSupportedDisplayModes(display)) {
            devRec.GetModes().emplace_back(mode.Width, mode.Height, mode.ColorDepth);
        }
        devRec.SetDefaultModeIndex(0);
    } else {
        // Provide at least one mode so the selector lets the device through.
        devRec.GetModes().emplace_back(
            hsG3DDeviceSelector::kDefaultWidth,
            hsG3DDeviceSelector::kDefaultHeight,
            hsG3DDeviceSelector::kDefaultDepth
        );
    }

    devRec.SetFudgeFactors(hsG3DDeviceRecord::kDefaultChipset);
}

void plDX12Enumerate::Enumerate(std::vector<hsG3DDeviceRecord>& records, hsDisplayHndl display)
{
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))))
        return;

    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);

        // Skip the software (WARP) adapter for the default enumeration.
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            continue;

        // Only advertise adapters that can actually create a D3D12 device.
        if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                     __uuidof(ID3D12Device), nullptr)))
            continue;

        hsG3DDeviceRecord devRec;
        IFillDeviceRecord(devRec, adapter.Get(), desc, display);
        records.emplace_back(std::move(devRec));
    }
}
