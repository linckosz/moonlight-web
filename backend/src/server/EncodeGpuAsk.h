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

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

class SessionPool;
struct StreamOwner;

/// The GPU each viewer chooses on a display's card, sent with the start of
/// its stream ("encodeGpu" in the body) and kept by its browser alone. The
/// server takes nothing from it but which of its own options it names.
namespace EncodeGpuAsk {

/// The longest GPU name taken from a request or a worker.
inline constexpr int kMaxNameLength = 128;
/// The highest rank among GPUs of one name taken from a request.
inline constexpr int kMaxNumber = 16;

/// The entry of @p options (the GPUs the server's own probe offers to encode
/// a physical display: NativeHostBackend::encodeGpuOptionsFor) that @p asked
/// names: an object whose "name" is a string of 1 to kMaxNameLength
/// characters and whose "number" is an integer from 1 to kMaxNumber. Other
/// keys are ignored. The server's own copy; empty for Auto (absent or null),
/// for anything else and for a GPU it does not offer.
QJsonObject physical(const QJsonValue& asked, const QJsonArray& options);

/// The same for the virtual display, whose card offers GPUs by name alone
/// (NativeHostBackend::virtualDisplayGpuOptions): the name of @p names that
/// @p asked's "name" is, the server's own copy; "" for Auto and for anything
/// else.
QString virtualDisplay(const QJsonValue& asked, const QJsonArray& names);

/// Whether @p asked holds something that is not Auto (absent or null): what
/// a refusal of it is counted by.
bool isAsked(const QJsonValue& asked);

/// Whether a start may choose the GPU that encodes its screen (@p screen, as
/// the multi-session gate names it: MultiSessionGate::sameScreen) on the host
/// @p hostUuid: when no slot of the pool but its own (@p ownSlot) streams that
/// screen now — a running encoder is never moved — or when this start is a
/// standby leg (@p standby: its quality switch) and each slot that streams it
/// is @p requester's, by the server's own record (SessionPool::Slot::owner).
bool mayAsk(const SessionPool& pool, int ownSlot, const QString& hostUuid, int appId,
            const QString& screen, bool standby, const StreamOwner& requester);

/// "encodeGpuName" and "encodeGpuNumber" in @p cfg, a stream's worker config,
/// from @p entry alone (physical()): whatever @p cfg held under those names is
/// dropped first. Nothing for Auto. The worker looks the GPU up in its own
/// probe and falls back to Auto when it cannot encode there.
void addTo(QJsonObject& cfg, const QJsonObject& entry);

/// The GPU a stream's worker says it encodes on (its "encodeGpu" event): the
/// "name", a string of 1 to kMaxNameLength characters; "" for anything else.
QString reported(const QJsonObject& event);

} // namespace EncodeGpuAsk
