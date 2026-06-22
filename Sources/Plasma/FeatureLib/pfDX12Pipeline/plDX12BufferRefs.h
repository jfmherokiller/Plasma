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
//////////////////////////////////////////////////////////////////////////////
//  plDX12BufferRefs.h - Hardware vertex and index buffer device refs for the
//                       Direct3D 12 backend. Mirrors plDXBufferRefs (DX9) and
//                       the Metal equivalents.
//////////////////////////////////////////////////////////////////////////////

#ifndef _plDX12BufferRefs_h_
#define _plDX12BufferRefs_h_

#include "HeadSpin.h"
#include "plDX12DeviceRef.h"

#include <d3d12.h>
#include <wrl/client.h>

class plGBufferGroup;
class plBitmap;

//// plDX12TextureRef /////////////////////////////////////////////////////////
class plDX12TextureRef : public plDX12DeviceRef
{
public:
    static const uint32_t kInvalidSlot = 0xFFFFFFFFu;

    Microsoft::WRL::ComPtr<ID3D12Resource> fTexture;  // default-heap texture
    DXGI_FORMAT     fFormat;
    uint32_t        fSrvSlot;   // index into the device's shader-visible SRV heap
    plBitmap*       fOwner;

    void                Link(plDX12TextureRef** back) { plDX12DeviceRef::Link((plDX12DeviceRef**)back); }
    plDX12TextureRef*   GetNext() { return (plDX12TextureRef*)fNext; }

    plDX12TextureRef()
        : fFormat(DXGI_FORMAT_UNKNOWN), fSrvSlot(kInvalidSlot), fOwner()
    { }

    virtual ~plDX12TextureRef();
    void Release() override;
};

//// plDX12VertexBufferRef ////////////////////////////////////////////////////
class plDX12VertexBufferRef : public plDX12DeviceRef
{
public:
    Microsoft::WRL::ComPtr<ID3D12Resource> fBuffer;       // GPU-side vertex data
    D3D12_VERTEX_BUFFER_VIEW               fView;

    uint32_t        fCount;        // vertex count
    uint32_t        fIndex;        // which buffer within the owner group
    uint32_t        fVertexSize;   // stride in bytes
    uint8_t         fFormat;       // plGBufferGroup vertex format

    plGBufferGroup* fOwner;
    uint8_t*        fData;         // optional CPU staging copy (volatile/skinned)

    uint32_t        fRefTime;

    enum {
        kRebuiltSinceUsed = 0x10,  // kDirty = 0x1 lives in hsGDeviceRef
        kVolatile         = 0x20,
        kSkinned          = 0x40
    };

    bool HasFlag(uint32_t f) const { return 0 != (fFlags & f); }
    void SetFlag(uint32_t f, bool on) { if (on) fFlags |= f; else fFlags &= ~f; }

    bool RebuiltSinceUsed() const { return HasFlag(kRebuiltSinceUsed); }
    void SetRebuiltSinceUsed(bool b) { SetFlag(kRebuiltSinceUsed, b); }

    bool Volatile() const { return HasFlag(kVolatile); }
    void SetVolatile(bool b) { SetFlag(kVolatile, b); }

    bool Skinned() const { return HasFlag(kSkinned); }
    void SetSkinned(bool b) { SetFlag(kSkinned, b); }

    bool Expired(uint32_t t) const { return Volatile() && (IsDirty() || (fRefTime != t)); }
    void SetRefTime(uint32_t t) { fRefTime = t; }

    void                   Link(plDX12VertexBufferRef** back) { plDX12DeviceRef::Link((plDX12DeviceRef**)back); }
    plDX12VertexBufferRef* GetNext() { return (plDX12VertexBufferRef*)fNext; }

    plDX12VertexBufferRef()
        : fView(), fCount(), fIndex(), fVertexSize(), fFormat(),
          fOwner(), fData(), fRefTime()
    { }

    virtual ~plDX12VertexBufferRef();
    void Release() override;
};

//// plDX12IndexBufferRef /////////////////////////////////////////////////////
class plDX12IndexBufferRef : public plDX12DeviceRef
{
public:
    Microsoft::WRL::ComPtr<ID3D12Resource> fBuffer;       // GPU-side index data
    D3D12_INDEX_BUFFER_VIEW                fView;
    uint32_t                              fBufferSize;    // allocated size in bytes

    uint32_t        fCount;        // index count
    uint32_t        fIndex;        // which buffer within the owner group
    plGBufferGroup* fOwner;
    uint32_t        fRefTime;

    enum {
        kRebuiltSinceUsed = 0x10,  // kDirty = 0x1 lives in hsGDeviceRef
        kVolatile         = 0x20
    };

    bool HasFlag(uint32_t f) const { return 0 != (fFlags & f); }
    void SetFlag(uint32_t f, bool on) { if (on) fFlags |= f; else fFlags &= ~f; }

    bool RebuiltSinceUsed() const { return HasFlag(kRebuiltSinceUsed); }
    void SetRebuiltSinceUsed(bool b) { SetFlag(kRebuiltSinceUsed, b); }

    bool Volatile() const { return HasFlag(kVolatile); }
    void SetVolatile(bool b) { SetFlag(kVolatile, b); }

    bool Expired(uint32_t t) const { return Volatile() && (IsDirty() || (fRefTime != t)); }
    void SetRefTime(uint32_t t) { fRefTime = t; }

    void                  Link(plDX12IndexBufferRef** back) { plDX12DeviceRef::Link((plDX12DeviceRef**)back); }
    plDX12IndexBufferRef* GetNext() { return (plDX12IndexBufferRef*)fNext; }

    plDX12IndexBufferRef()
        : fView(), fBufferSize(), fCount(), fIndex(), fOwner(), fRefTime()
    { }

    virtual ~plDX12IndexBufferRef();
    void Release() override;
};

#endif // _plDX12BufferRefs_h_
