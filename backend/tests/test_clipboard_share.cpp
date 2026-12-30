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

// Whose session has the host clipboard, and from when: a scripted clipboard,
// the real one is never touched.

#include "test_framework.h"
#include "streaming/ClipboardBridge.h"
#include "streaming/ClipboardShare.h"

#include <QEventLoop>
#include <QMimeData>
#include <QObject>
#include <QSemaphore>
#include <QStringList>
#include <QThread>
#include <QTimer>

namespace {

void pump(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

/// A host clipboard, the bridge on it, and one stream's relay with its share.
struct Host
{
    bool counts = true; ///< the system numbers its copies
    quint32 number = 7;
    QMimeData data;
    int reads = 0;
    QStringList written;
    QStringList sent;
    ClipboardBridge bridge{
        {{[this]() { return counts ? number : 0u; }, [this]() -> const QMimeData* { return &data; },
          [this]() {
              ++reads;
              return data.text();
          }},
         [this](const QString& text) { written.append(text); }}};
    ClipboardShare share;
    QObject relay;

    void attach(bool open, bool fromStart = true)
    {
        share.attach(&bridge, &relay, open, fromStart,
                     [this](const QString& text) { sent.append(text); });
    }
    void copyUntold(const char* text)
    {
        data.setText(QString::fromLatin1(text));
        ++number;
    }
    void copy(const char* text)
    {
        copyUntold(text);
        bridge.onClipboardChanged();
    }
    void settle() const { pump(ClipboardBridge::kSettleMs + 100); }
    void paste(const char* text)
    {
        share.paste(nullptr, QString::fromLatin1(text), false);
        pump(0);
    }
};

void testClosed()
{
    for (const bool counts : {true, false}) {
        SECTION("clipboard share: closed, the host's is not read and nothing comes in");
        Host h;
        h.counts = counts;
        h.copy("before the stream");
        h.attach(false);
        h.share.arrived();
        h.copy("while closed");
        h.settle();
        h.paste("from the page");
        CHECK(h.share.attached() && !h.share.open());
        CHECK_EQ(h.reads, 0);
        CHECK(h.sent.isEmpty());
        CHECK(h.written.isEmpty());

        SECTION("clipboard share: opened under the stream, the copies made from then on");
        h.share.setOpen(true);
        CHECK(h.share.open());
        h.share.arrived();
        h.settle();
        CHECK_EQ(h.reads, 0);
        CHECK(h.sent.isEmpty());
        h.copy("after");
        h.settle();
        CHECK(h.sent == QStringList{QStringLiteral("after")});
        h.paste("from the page");
        CHECK(h.written == QStringList{QStringLiteral("from the page")});
        // The text that was there, copied once more: a new copy.
        h.copy("while closed");
        h.settle();
        CHECK_EQ(h.sent.size(), 2);
    }

    SECTION("clipboard share: a copy made just before it opens, told just after, stays");
    {
        Host h;
        h.attach(false);
        h.copyUntold("before");
        h.share.setOpen(true);
        h.bridge.onClipboardChanged();
        h.settle();
        CHECK(h.sent.isEmpty());
        h.copy("after");
        h.settle();
        CHECK(h.sent == QStringList{QStringLiteral("after")});
    }

    SECTION("clipboard share: the numbers of the copies wrap");
    {
        Host h;
        h.number = 0xFFFFFFFEu;
        h.attach(false);
        h.share.setOpen(true);
        h.copy("last");
        h.settle();
        h.number = 0;
        h.copy("first");
        h.settle();
        CHECK_EQ(h.sent.size(), 2);
    }

    SECTION("clipboard share: another machine's stream has none");
    {
        Host h;
        h.share.setOpen(true);
        h.share.arrived();
        h.paste("from the page");
        CHECK(!h.share.attached() && !h.share.open());
        CHECK(h.written.isEmpty());
    }
}

void testOpenFromTheStart()
{
    SECTION("clipboard share: open since the start, the copy made before is told on arrival");
    {
        Host h;
        h.copy("before the page");
        h.attach(true);
        h.share.arrived();
        h.settle();
        CHECK(h.sent == QStringList{QStringLiteral("before the page")});
    }

    SECTION("clipboard share: opened before its relay was there, it is not");
    {
        Host h;
        h.copy("before");
        h.attach(true, false);
        h.share.arrived();
        h.settle();
        CHECK(h.sent.isEmpty());
        h.copy("after");
        h.settle();
        CHECK(h.sent == QStringList{QStringLiteral("after")});
    }

    SECTION("clipboard share: closed and opened again before the page came, neither");
    {
        Host h;
        h.attach(true);
        h.share.setOpen(false);
        h.copy("while closed");
        h.share.setOpen(true);
        h.share.arrived();
        h.settle();
        CHECK(h.sent.isEmpty());
    }
}

void testClosing()
{
    SECTION("clipboard share: closed, it stops both ways at once");
    {
        Host h;
        h.attach(true);
        h.copy("open");
        h.settle();
        CHECK_EQ(h.sent.size(), 1);
        const int reads = h.reads;
        // A copy settling and a paste on its way, as the level goes down.
        h.copy("settling");
        h.share.paste(nullptr, QStringLiteral("on its way"), false);
        h.share.setOpen(false);
        CHECK(!h.share.open());
        h.settle();
        h.copy("while closed");
        h.settle();
        h.paste("while closed");
        CHECK_EQ(h.reads, reads);
        CHECK_EQ(h.sent.size(), 1);
        CHECK(h.written.isEmpty());
    }

    SECTION("clipboard share: opened again at once, what was on its way stays dropped");
    {
        Host h;
        h.attach(true);
        h.copy("settling");
        h.share.paste(nullptr, QStringLiteral("on its way"), false);
        h.share.setOpen(false);
        h.copyUntold("while closed");
        h.bridge.onClipboardChanged();
        h.share.setOpen(true);
        h.settle();
        CHECK(h.sent.isEmpty());
        CHECK(h.written.isEmpty());
        h.copy("after");
        h.settle();
        CHECK(h.sent == QStringList{QStringLiteral("after")});
    }

    SECTION("clipboard share: a copy already on its way to the relay's thread is dropped");
    {
        QStringList sent;
        QSemaphore gate;
        Host h;
        QThread thread;
        auto* relay = new QObject;
        ClipboardShare share;
        share.attach(&h.bridge, relay, true, true,
                     [&sent](const QString& text) { sent.append(text); });
        relay->moveToThread(&thread);
        thread.start();
        QMetaObject::invokeMethod(
            relay,
            [&gate, &share]() {
                gate.acquire();
                share.setOpen(false);
            },
            Qt::QueuedConnection);
        h.copy("on its way");
        h.settle();
        CHECK_EQ(h.reads, 1);
        gate.release();
        QMetaObject::invokeMethod(relay, []() {}, Qt::BlockingQueuedConnection);
        CHECK(!share.open());
        relay->deleteLater();
        thread.quit();
        thread.wait();
        CHECK(sent.isEmpty());
    }
}

} // namespace

void run_clipboard_share_tests()
{
    testClosed();
    testOpenFromTheStart();
    testClosing();
}
