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

#include "mw/native/Capabilities.h"

namespace mw::native {

/// The GPU the portal's virtual display is rendered on, which is where its
/// buffers come from: the compositor's — the GPU of the primary screen, when
/// the probe knows it. Not the GPU that encodes: on a machine whose screens
/// hang off an NVIDIA and whose Intel encodes (Linux: no VA-API encoder on the
/// NVIDIA), the compositor still draws the virtual display on the NVIDIA, and
/// a portal offered the Intel's buffer layouts finds no format it can give
/// ("no more input formats"). Named after the right GPU, the display is read
/// back there and encoded on the other (the cross-GPU pair) — and on a machine
/// whose primary GPU encodes, which is every one-GPU machine, nothing moves.
///
/// Without a primary screen on a known GPU: the first GPU that encodes, as
/// before, then the first GPU at all, then -1.
inline int portalVirtualGpuId(const Capabilities& caps)
{
    for (const DisplayInfo& d : caps.displays)
        if (d.primary && d.gpuId >= 0 && d.kind != DisplayKind::Virtual) return d.gpuId;
    for (const GpuInfo& g : caps.gpus)
        if (!g.encoders.empty() && !g.codecs.empty()) return g.id;
    return caps.gpus.empty() ? -1 : caps.gpus.front().id;
}

} // namespace mw::native
