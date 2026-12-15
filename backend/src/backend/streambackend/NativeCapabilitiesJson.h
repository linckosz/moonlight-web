/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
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

#include <QJsonArray>
#include <QJsonObject>

/**
 * The native engine's probe result as JSON — the shape it travels in between
 * the `--native-probe` child (which runs where the desktop is) and the server
 * (which may not).
 *
 * Enums go over as their numeric values: both ends are the same executable, so
 * the numbers agree by construction, and a `schema` field guards the one case
 * where they might not — an update replaced the file on disk under a running
 * service. A reader that sees another schema rejects the whole object rather
 * than trusting half of it.
 */
namespace NativeCapabilitiesJson {

constexpr int kSchema = 1;

QJsonObject toJson(const mw::native::Capabilities& caps);

/// False when `obj` is not a probe result of this schema; `out` is then left
/// as an unavailable result with ProbeFailed and a diagnostic.
bool fromJson(const QJsonObject& obj, mw::native::Capabilities& out);

/// What a display card says about the GPU that draws it (issue raised on
/// DualRTX, 01/11/2026: two GPUs, and nothing told which screen was on which):
/// {"gpu": its name} with {"gpuNumber": n} when another GPU of the machine has
/// the same name — n counts those namesakes in the OS's order, from 1. Empty on
/// a machine with a single GPU, where the line would say nothing, and for a
/// @p gpuId that names none.
QJsonObject displayGpu(const mw::native::Capabilities& caps, int gpuId);

/// The GPUs a display card offers to encode its display on (device.gpuChoice):
/// each GPU that has an encoder and a codec, as {"name", "number"} — number
/// counts the GPUs of that name in the OS's order, from 1, as displayGpu and
/// the stream's worker do (SessionConfig::encodeGpuName). Empty, and no
/// choice on the card, on a machine with a single GPU or where no GPU but the
/// one that draws the display (@p displayGpuId) has an encoder.
QJsonArray encodeGpuOptions(const mw::native::Capabilities& caps, int displayGpuId);

} // namespace NativeCapabilitiesJson
