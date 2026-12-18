/*
 * MoonlightWeb — native capture & encoding engine.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "OpenH264Encoder.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace mw::native::encode {

/// Where an NV12 picture is to be written: a luma plane and an interleaved
/// chroma plane, each with its own pitch, the size the encoder encodes.
struct Nv12Destination
{
    uint8_t* y = nullptr;
    uint8_t* uv = nullptr;
    int pitchY = 0;
    int pitchUV = 0;
    int width = 0;
    int height = 0;
};

/// Whether @p src can be written into @p dst whole: both planes there, pitches
/// that hold a row, and the same size — the converter is built at the size
/// the encoder settled on, so any other size is a bug, not a crop to make.
inline bool nv12UploadFits(const I420Picture& src, const Nv12Destination& dst)
{
    if (!src.y || !src.u || !src.v || !dst.y || !dst.uv) return false;
    if (src.width <= 0 || src.height <= 0) return false;
    if (src.width != dst.width || src.height != dst.height) return false;
    const int chromaWidth = (src.width + 1) / 2;
    return src.strideY >= src.width && src.strideU >= chromaWidth && src.strideV >= chromaWidth &&
           dst.pitchY >= dst.width && dst.pitchUV >= 2 * chromaWidth;
}

/// The I420 picture the readback (or the CPU conversion) made, written as NV12
/// into the encoder's own surface: luma row for row, chroma interleaved U then
/// V. Odd sizes round the chroma up, as 4:2:0 does. False, nothing written,
/// when it does not fit (nv12UploadFits).
inline bool uploadI420AsNv12(const I420Picture& src, const Nv12Destination& dst)
{
    if (!nv12UploadFits(src, dst)) return false;
    for (int row = 0; row < src.height; ++row)
        std::memcpy(dst.y + static_cast<size_t>(row) * dst.pitchY,
                    src.y + static_cast<size_t>(row) * src.strideY,
                    static_cast<size_t>(src.width));
    const int chromaWidth = (src.width + 1) / 2;
    const int chromaHeight = (src.height + 1) / 2;
    for (int row = 0; row < chromaHeight; ++row) {
        const uint8_t* u = src.u + static_cast<size_t>(row) * src.strideU;
        const uint8_t* v = src.v + static_cast<size_t>(row) * src.strideV;
        uint8_t* out = dst.uv + static_cast<size_t>(row) * dst.pitchUV;
        for (int x = 0; x < chromaWidth; ++x) {
            out[2 * x] = u[x];
            out[2 * x + 1] = v[x];
        }
    }
    return true;
}

} // namespace mw::native::encode
