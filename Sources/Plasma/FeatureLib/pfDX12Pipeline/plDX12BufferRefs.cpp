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

#include "plDX12BufferRefs.h"

#include "plDrawable/plGBufferGroup.h"
#include "plGImage/plBitmap.h"

//// plDX12TextureRef /////////////////////////////////////////////////////////
plDX12TextureRef::~plDX12TextureRef()
{
    Release();
}

void plDX12TextureRef::Release()
{
    // Do NOT touch fOwner->SetDeviceRef() here: this ref is only ever destroyed
    // because the owner is already dropping its reference (UnRef), and
    // SetDeviceRef() would UnRef `this` again -> re-entrant destructor / crash.
    // The base dtor unlinks us from the device's ref list.
    fTexture.Reset();
    // NOTE: the SRV heap slot (fSrvSlot) is intentionally not reclaimed yet -
    // the device uses a simple bump allocator. Reclaiming slots is a TODO.
    fSrvSlot = kInvalidSlot;

    SetDirty(true);
}

//// plDX12VertexBufferRef ////////////////////////////////////////////////////
plDX12VertexBufferRef::~plDX12VertexBufferRef()
{
    Release();
}

void plDX12VertexBufferRef::Release()
{
    // See plDX12TextureRef::Release - don't call back into the owner here
    // (the owner is already dropping its reference; re-entrancy would crash).
    fBuffer.Reset();
    fView = {};

    delete[] fData;
    fData = nullptr;

    SetDirty(true);
}

//// plDX12IndexBufferRef /////////////////////////////////////////////////////
plDX12IndexBufferRef::~plDX12IndexBufferRef()
{
    Release();
}

void plDX12IndexBufferRef::Release()
{
    // See plDX12TextureRef::Release - don't call back into the owner here.
    fBuffer.Reset();
    fView = {};
    fBufferSize = 0;

    SetDirty(true);
}
