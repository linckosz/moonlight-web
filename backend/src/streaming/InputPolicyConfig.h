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

// The input policy a stream worker starts with, read from the config the
// server writes to it. Apart from InputPolicy.h, which stays free of JSON.

#include "InputPolicy.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>
#include <QString>

namespace InputMsg {

/// What a worker's config grants, field by field: "inputPolicy" must be an
/// object, and each of gamepad, keyboardMouse and hid is granted only by a
/// JSON true. Anything else, the field absent, or no policy at all, grants
/// nothing: such a stream shows the host and sends nothing to it. The server
/// names every grant, the owner's own stream's included. plainHttp is never
/// read here: the worker sets it from the config's own key.
inline Policy policyFromConfig(const QJsonObject& cfg)
{
    Policy policy;
    policy.gamepad = false;
    policy.keyboardMouse = false;
    policy.hid = false;
    const QJsonValue given = cfg.value(QStringLiteral("inputPolicy"));
    if (!given.isObject()) return policy;
    const QJsonObject pol = given.toObject();
    const auto granted = [&pol](const char* key) {
        const QJsonValue field = pol.value(QLatin1String(key));
        return field.isBool() && field.toBool();
    };
    policy.gamepad = granted("gamepad");
    policy.keyboardMouse = granted("keyboardMouse");
    policy.hid = granted("hid");
    return policy;
}

/// Whether the config names a policy at all (an object under "inputPolicy").
inline bool policyGiven(const QJsonObject& cfg)
{
    return cfg.value(QStringLiteral("inputPolicy")).isObject();
}

/// The policy of a TV on plain HTTP (issue #42), as the worker starts it when
/// its config says plainHttp: gamepad and keyboardMouse each as the config's
/// inputPolicy grants them, never the HID passthrough, and plainHttp set, so
/// that only the messages allowedPlainHttp() names act on the host. Reads the
/// inputPolicy object only.
inline Policy plainHttpPolicyFromConfig(const QJsonObject& cfg)
{
    const QJsonObject pol = cfg.value(QStringLiteral("inputPolicy")).toObject();
    Policy policy;
    policy.gamepad = pol.value(QStringLiteral("gamepad")).toBool(false);
    policy.keyboardMouse = pol.value(QStringLiteral("keyboardMouse")).toBool(false);
    policy.hid = false;
    policy.plainHttp = true;
    return policy;
}

/// The policy a "setPolicy" command asks of a running stream. A TV on plain
/// HTTP (@p plainHttp) stays one: no HID device, and the messages
/// allowedPlainHttp() names.
inline Policy policyFromCommand(const QJsonObject& msg, bool plainHttp)
{
    Policy policy;
    policy.gamepad = msg.value(QStringLiteral("gamepad")).toBool(false);
    policy.keyboardMouse = msg.value(QStringLiteral("keyboardMouse")).toBool(false);
    policy.hid = !plainHttp && msg.value(QStringLiteral("hid")).toBool(false);
    policy.plainHttp = plainHttp;
    return policy;
}

} // namespace InputMsg
