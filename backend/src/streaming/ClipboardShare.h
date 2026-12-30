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

#include <QMetaObject>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

class ClipboardBridge;
class IMediaEngine;
class QObject;

/// One session's share of the host clipboard: open while its level gives it
/// every input (InputMsg::Policy::unrestricted), closed otherwise, and moved
/// from one to the other under a running stream.
///
/// Closed, the session listens to nothing: the host clipboard is not read for
/// it, and nothing is kept for later. Opened under a running stream, it takes
/// the copies made from then on, not the one already there. Closed again,
/// it stops both ways at once: a copy on its way to the page is dropped, and
/// so is a paste on its way to the host.
///
/// Owned by the relay it sends through. attach() runs on the main thread,
/// before the relay moves to its own; setOpen() on the relay's thread from
/// then on. open(), arrived() and paste() may run on any.
class ClipboardShare
{
public:
    using Send = std::function<void(const QString&)>;

    /// @p relay: whose thread @p send runs on, and whose end is this one's.
    /// @p open: the level it starts at. @p fromStart: it had that level from
    /// the first moment, so the copy made before the page came is its own.
    void attach(ClipboardBridge* bridge, QObject* relay, bool open, bool fromStart, Send send);
    /// Whether it could ever open: this machine is the host.
    bool attached() const { return m_Bridge != nullptr; }
    bool open() const { return isOpen(m_Turn->load()); }
    /// Its level moved. Nothing before attach().
    void setOpen(bool open);
    /// The page came: the copy made before is sent to a session open since its
    /// start.
    void arrived();
    /// The page pasted (ClipboardBridge::pasteFromClient). Nothing when closed.
    void paste(IMediaEngine* engine, const QString& text, bool wrapCtrl);

private:
    static bool isOpen(quint32 turn) { return (turn & 1u) != 0; }
    /// Take the copies numbered after @p since, every one with @p all.
    void listen(bool all, quint32 since);

    ClipboardBridge* m_Bridge = nullptr;
    QObject* m_Relay = nullptr;
    Send m_Send;
    QMetaObject::Connection m_Listening;
    /// One more at each move, odd while open: what was on its way under
    /// another turn is dropped. Shared with the pastes under way.
    std::shared_ptr<std::atomic<quint32>> m_Turn = std::make_shared<std::atomic<quint32>>(0);
    std::atomic<bool> m_FromStart{false};
};
