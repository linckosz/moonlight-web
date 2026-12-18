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

// The cross-GPU pair's last hop (encode/Nv12Upload.h): an I420 picture read
// back from the display's GPU, written as NV12 into the encoding GPU's
// surface — luma row for row, chroma interleaved U then V, each side with
// its own pitch, odd sizes rounding the chroma up. Nothing written when the
// sizes differ.

#include "encode/Nv12Upload.h"
#include "native_test_framework.h"

#include <cstdint>
#include <vector>

using namespace mw::native::encode;

namespace {

struct Source
{
    std::vector<uint8_t> y, u, v;
    I420Picture picture;
};

/// A @p width × @p height picture whose every byte says where it came from:
/// luma = row * 16 + column, U = 100 + column, V = 200 + row. Strides wider
/// than the rows, as a readback's are.
Source makeSource(int width, int height)
{
    Source s;
    const int cw = (width + 1) / 2;
    const int ch = (height + 1) / 2;
    const int strideY = width + 8;
    const int strideC = cw + 4;
    s.y.assign(static_cast<size_t>(strideY) * height, 0xEE);
    s.u.assign(static_cast<size_t>(strideC) * ch, 0xEE);
    s.v.assign(static_cast<size_t>(strideC) * ch, 0xEE);
    for (int r = 0; r < height; ++r)
        for (int c = 0; c < width; ++c)
            s.y[static_cast<size_t>(r) * strideY + c] = static_cast<uint8_t>(r * 16 + c);
    for (int r = 0; r < ch; ++r)
        for (int c = 0; c < cw; ++c) {
            s.u[static_cast<size_t>(r) * strideC + c] = static_cast<uint8_t>(100 + c);
            s.v[static_cast<size_t>(r) * strideC + c] = static_cast<uint8_t>(200 + r);
        }
    s.picture.y = s.y.data();
    s.picture.u = s.u.data();
    s.picture.v = s.v.data();
    s.picture.strideY = strideY;
    s.picture.strideU = strideC;
    s.picture.strideV = strideC;
    s.picture.width = width;
    s.picture.height = height;
    return s;
}

} // namespace

void run_nv12_upload_tests()
{
    SECTION("Nv12Upload — luma row for row, chroma interleaved, the destination's pitches");
    {
        const int w = 6, h = 4;
        Source s = makeSource(w, h);
        const int pitchY = 16, pitchUV = 16;
        std::vector<uint8_t> y(static_cast<size_t>(pitchY) * h, 0);
        std::vector<uint8_t> uv(static_cast<size_t>(pitchUV) * (h / 2), 0);
        Nv12Destination dst{y.data(), uv.data(), pitchY, pitchUV, w, h};
        CHECK(uploadI420AsNv12(s.picture, dst));
        bool lumaRight = true;
        for (int r = 0; r < h; ++r)
            for (int c = 0; c < w; ++c)
                lumaRight = lumaRight && y[static_cast<size_t>(r) * pitchY + c] == r * 16 + c;
        CHECK(lumaRight);
        // Past the row, the pitch's padding is left alone.
        CHECK(y[w] == 0);
        bool chromaRight = true;
        for (int r = 0; r < h / 2; ++r)
            for (int c = 0; c < w / 2; ++c) {
                chromaRight = chromaRight && uv[static_cast<size_t>(r) * pitchUV + 2 * c] == 100 + c;
                chromaRight =
                    chromaRight && uv[static_cast<size_t>(r) * pitchUV + 2 * c + 1] == 200 + r;
            }
        CHECK(chromaRight);
    }

    SECTION("Nv12Upload — an odd size rounds the chroma up, as 4:2:0 does");
    {
        const int w = 5, h = 3;
        Source s = makeSource(w, h);
        std::vector<uint8_t> y(static_cast<size_t>(8) * h, 0);
        std::vector<uint8_t> uv(static_cast<size_t>(8) * 2, 0);
        Nv12Destination dst{y.data(), uv.data(), 8, 8, w, h};
        CHECK(uploadI420AsNv12(s.picture, dst));
        // Three chroma columns, two chroma rows: the last pair is there.
        CHECK(uv[4] == 102);
        CHECK(uv[5] == 200);
        CHECK(uv[8 + 4] == 102);
        CHECK(uv[8 + 5] == 201);
        CHECK(y[2 * 8 + 4] == 2 * 16 + 4);
    }

    SECTION("Nv12Upload — another size, a missing plane or a pitch too short: nothing written");
    {
        const int w = 6, h = 4;
        Source s = makeSource(w, h);
        std::vector<uint8_t> y(static_cast<size_t>(16) * h, 0);
        std::vector<uint8_t> uv(static_cast<size_t>(16) * 2, 0);
        Nv12Destination dst{y.data(), uv.data(), 16, 16, w, h};

        Nv12Destination other = dst;
        other.width = 8;
        CHECK(!uploadI420AsNv12(s.picture, other));
        other = dst;
        other.height = 2;
        CHECK(!uploadI420AsNv12(s.picture, other));
        other = dst;
        other.pitchY = 4;
        CHECK(!uploadI420AsNv12(s.picture, other));
        other = dst;
        other.pitchUV = 5;
        CHECK(!uploadI420AsNv12(s.picture, other));
        other = dst;
        other.uv = nullptr;
        CHECK(!uploadI420AsNv12(s.picture, other));
        I420Picture none = s.picture;
        none.v = nullptr;
        CHECK(!uploadI420AsNv12(none, dst));
        // Nothing was written by any of them.
        bool untouched = true;
        for (uint8_t b : y) untouched = untouched && b == 0;
        for (uint8_t b : uv) untouched = untouched && b == 0;
        CHECK(untouched);
    }
}
