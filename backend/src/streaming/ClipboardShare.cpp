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

#include "ClipboardShare.h"
#include "ClipboardBridge.h"

#include <QObject>
#include <QtDebug>

#include <utility>

void ClipboardShare::attach(ClipboardBridge* bridge, QObject* relay, bool open, bool fromStart,
                            Send send)
{
    m_Bridge = bridge;
    m_Relay = relay;
    m_Send = std::move(send);
    if (!open) return;
    m_Turn->store(1);
    m_FromStart = fromStart;
    listen(fromStart, m_Bridge->copyNumber());
}

void ClipboardShare::setOpen(bool open)
{
    if (!attached() || open == this->open()) return;
    // From here on it is no session open since its start.
    m_FromStart = false;
    if (open) {
        // Read first: a copy made from here on has a higher number.
        const quint32 since = m_Bridge->copyNumber();
        m_Turn->fetch_add(1);
        listen(false, since);
    } else {
        m_Turn->fetch_add(1);
        QObject::disconnect(m_Listening);
        m_Bridge->forget();
    }
    qInfo() << "[ClipboardShare] Host clipboard" << (open ? "opened to" : "closed to")
            << "this stream, at its new level";
}

void ClipboardShare::listen(bool all, quint32 since)
{
    const quint32 turn = m_Turn->load();
    m_Listening = QObject::connect(m_Bridge, &ClipboardBridge::hostTextChanged, m_Relay,
                                   [this, all, since, turn](const QString& text, quint32 copy) {
                                       // Closed since, or closed and opened again.
                                       if (m_Turn->load() != turn) return;
                                       // The copy that was there, told late. The number may wrap.
                                       if (!all && static_cast<qint32>(copy - since) <= 0) return;
                                       m_Send(text);
                                   });
}

void ClipboardShare::arrived()
{
    if (attached() && open() && m_FromStart) m_Bridge->requestAnnounce();
}

void ClipboardShare::paste(IMediaEngine* engine, const QString& text, bool wrapCtrl)
{
    const quint32 turn = m_Turn->load();
    if (!attached() || !isOpen(turn)) return;
    m_Bridge->pasteFromClient(engine, text, wrapCtrl,
                              [now = m_Turn, turn]() { return now->load() == turn; });
}
