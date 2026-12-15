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
#include <QString>

#include <functional>
#include <optional>

class AppSettings;
class RestRouter;

/// What POST /api/hosts/:id/display-gpu takes from the server around it, as
/// functions: the tests stand in for the native host and its probe.
struct DisplayGpuDeps
{
    /// The native host's id (NativeHostBackend::hostUuid): its displays alone
    /// have a card that offers the choice.
    QString hostUuid;
    /// Whether the cards offer it on this machine
    /// (NativeHostBackend::encodeGpuChoiceOffered).
    std::function<bool()> offered;
    /// The physical display the card @p appId stands for, resolved by the
    /// server as a stream's start does (NativeHostBackend::isDisplayCard,
    /// displayKeyForApp): its key, never sent to the browser, and the GPUs its
    /// card offers now, empty for no choice
    /// (NativeHostBackend::encodeGpuOptionsFor). Nothing for an id that is no
    /// physical display's card here now.
    struct Card
    {
        QString key;
        QJsonArray options;
    };
    std::function<std::optional<Card>(int appId)> cardFor;
};

/// Register POST /api/hosts/:id/display-gpu {"appId", "gpu": {"name",
/// "number"} or null}: the GPU that encodes a physical display's streams,
/// chosen on its card (by the card's app id) on a Windows PC with several
/// (device.gpuChoice), or null for Auto.
/// The host administrator's alone, as the virtual display's GPU; stored in
/// the settings file (AppSettings::setDisplayEncodeGpu), read as each stream
/// of that display starts. A stream already running keeps its encoder.
void registerDisplayGpuRoute(RestRouter& router, AppSettings& appSettings, DisplayGpuDeps deps);

/// What a stream of the display @p displayKey is told about the GPU the owner
/// chose on its card to encode it: "encodeGpuName" and "encodeGpuNumber" in
/// @p cfg, the stream's worker config, from @p appSettings alone
/// (AppSettings::displayEncodeGpu). Whatever @p cfg held under those names is
/// dropped first: never a request's. Nothing for Auto, and where the cards do
/// not offer the choice (@p offered false). The worker looks the GPU up in its
/// own probe and falls back to Auto when it cannot encode there.
void addEncodeGpu(QJsonObject& cfg, const AppSettings& appSettings, const QString& displayKey,
                  bool offered);
