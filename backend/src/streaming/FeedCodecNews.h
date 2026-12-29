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

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <mutex>

/**
 * The codec the shared feed goes to, said to the page of a stream that watches
 * it (`feedcodec`): the page comes back in that codec. The feed may say it
 * while the page is still connecting. A relay keeps it here: it sends what
 * changed() returns on the channel it has, and due() on the one that opens.
 * A page that hears it twice acts once. Any thread.
 */
class FeedCodecNews
{
public:
    /// The feed goes @p codec: the message for the page, kept for a page that
    /// is not there yet.
    QByteArray changed(const QString& codec)
    {
        const QByteArray message =
            QJsonDocument(QJsonObject{{QStringLiteral("type"), QStringLiteral("feedcodec")},
                                      {QStringLiteral("codec"), codec}})
                .toJson(QJsonDocument::Compact);
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Message = message;
        return message;
    }

    /// For the page whose channel opens: empty when the feed said nothing.
    QByteArray due() const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Message;
    }

private:
    mutable std::mutex m_Mutex;
    QByteArray m_Message;
};
