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


// The GPU the portal's virtual display is named after (core/PortalVirtualGpu.h):
// the compositor's — the primary screen's — so that a screen on a GPU that
// cannot encode is read back there and encoded on another, and nothing moves
// on a machine whose primary GPU encodes.

#include "core/PortalVirtualGpu.h"
#include "native_test_framework.h"

using namespace mw::native;

namespace {

GpuInfo gpu(int id, bool encodes)
{
    GpuInfo g;
    g.id = id;
    if (encodes) {
        g.encoders.push_back(EncoderApi::VaApi);
        g.codecs.push_back(Codec::H264);
    }
    return g;
}

DisplayInfo display(int gpuId, bool primary, DisplayKind kind = DisplayKind::Unknown)
{
    DisplayInfo d;
    d.gpuId = gpuId;
    d.primary = primary;
    d.kind = kind;
    return d;
}

} // namespace

void run_portal_virtual_gpu_tests()
{
    SECTION("PortalVirtualGpu — the primary screen's GPU, even when it cannot encode");
    {
        // An Intel (0) that encodes, an NVIDIA (1) with both screens.
        Capabilities caps;
        caps.gpus = {gpu(0, true), gpu(1, false)};
        caps.displays = {display(1, true), display(1, false)};
        CHECK_EQ(portalVirtualGpuId(caps), 1);
    }

    SECTION("PortalVirtualGpu — one GPU, or a primary GPU that encodes: as before");
    {
        Capabilities one;
        one.gpus = {gpu(0, true)};
        one.displays = {display(0, true)};
        CHECK_EQ(portalVirtualGpuId(one), 0);

        // A laptop: the panel on the Intel, which encodes; the NVIDIA idle.
        Capabilities laptop;
        laptop.gpus = {gpu(0, true), gpu(1, false)};
        laptop.displays = {display(0, true)};
        CHECK_EQ(portalVirtualGpuId(laptop), 0);
    }

    SECTION("PortalVirtualGpu — no primary screen known: the first GPU that encodes, then any");
    {
        Capabilities caps;
        caps.gpus = {gpu(3, false), gpu(4, true)};
        CHECK_EQ(portalVirtualGpuId(caps), 4);
        // A primary with no GPU, or a virtual one, says nothing.
        caps.displays = {display(-1, true), display(3, true, DisplayKind::Virtual)};
        CHECK_EQ(portalVirtualGpuId(caps), 4);

        Capabilities none;
        none.gpus = {gpu(7, false)};
        CHECK_EQ(portalVirtualGpuId(none), 7);
        CHECK_EQ(portalVirtualGpuId(Capabilities{}), -1);
    }
}
