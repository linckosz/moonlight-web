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

#include "common/Logger.h"

#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <functional>

/**
 * `moonlightweb --open-link` / `--print-link`: ask the running server for the
 * link its owner opens its pages with, then open it or print it.
 *
 * --open-link run from the installer's last page has nobody to read its
 * output. So when it cannot open the owner's link, it writes the cause to its
 * own log (one line, the cause alone: never a link, a key or a nonce), and
 * opens this machine's admin page without a key instead, as a second launch
 * from the Start menu does when the running server cannot be asked
 * (surfaceRunningServer).
 *
 * The rule is free of the server, of the channel and of the browser, so it is
 * tested as it is (tests/test_owner_link_open.cpp).
 */
namespace OwnerLinkOpen {

/// One answer of the running server to GET /api/server/remote-link.
struct Reply
{
    bool ok = false;      ///< answered with a 2xx
    int httpStatus = 0;   ///< 0: it could not be asked at all
    QString error;        ///< the channel's reason, for the terminal only
    QString url;          ///< the link, or the handoff page (open=1); empty: none
    bool pending = false; ///< the internet link is wanted and not up yet
};

/// What the command does to the world, given to it. Each may be left empty
/// but `ask`, and an empty one does nothing.
struct Deps
{
    std::function<bool()> running;                              ///< a server answers here
    std::function<bool()> booth;                                ///< it runs as a booth
    std::function<Reply(const QString& target)> ask;            ///< one question to it
    std::function<void(int ms)> pause;                          ///< between two questions
    std::function<void(const QString& url)> open;               ///< the browser
    std::function<void(const QString& text)> say;               ///< standard output
    std::function<void(bool warning, const QString& line)> log; ///< its log file
};

struct Options
{
    bool print = false; ///< --print-link: print the link, never open it
    /// Open @ref fallbackUrl when the owner's link could not be opened. Off
    /// for --print-link, under --dev and under --autostart: there, nobody
    /// asked for a page.
    bool fallback = false;
    QString fallbackUrl;    ///< keylessAdminUrl() of the port in the settings
    QString notRunningText; ///< what a terminal is told when no server answers
};

/// How many times a link that is only "not yet" is asked again, and the pause
/// between two of those questions.
constexpr int kAttempts = 30;
constexpr int kPauseMs = 700;

/// This machine's admin page, without a key: no query, no fragment. What a
/// second launch opens when the running server cannot be asked, and what
/// --open-link opens when no owner's link could be. Served by the
/// self-signed certificate: the browser may ask to accept it first.
inline QString keylessAdminUrl(quint16 httpsPort)
{
    const QString base = httpsPort == 443 ? QStringLiteral("https://localhost")
                                          : QStringLiteral("https://localhost:%1").arg(httpsPort);
    return base + QStringLiteral("/admin");
}

/// The question asked of the server.
inline QString target(bool print, bool booth)
{
    QStringList query;
    if (!print) query << QStringLiteral("open=1");
    if (!booth) query << QStringLiteral("p=/admin");
    return QStringLiteral("/api/server/remote-link") +
           (query.isEmpty() ? QString() : QLatin1Char('?') + query.join(QLatin1Char('&')));
}

/// Run the command: 0 when the owner's link was opened or printed, 1 when it
/// could not be (the keyless page may have been opened instead).
inline int run(const Deps& d, const Options& o)
{
    const auto say = [&d](const QString& text) {
        if (d.say) d.say(text);
    };
    // Only --open-link writes a log: --print-link's output is its answer.
    const auto log = [&d, &o](bool warning, const QString& line) {
        if (!o.print && d.log) d.log(warning, QStringLiteral("[OpenLink] ") + line);
    };
    // The cause alone, in the log; then, when allowed, the keyless page.
    const auto failed = [&](const QString& cause, const QString& text) {
        say(text);
        log(true, QStringLiteral("the owner's link was not opened: ") + cause);
        if (!o.print && o.fallback && !o.fallbackUrl.isEmpty() && d.open) {
            d.open(o.fallbackUrl);
            log(false,
                QStringLiteral(
                    "gave this machine's admin page, without a key, to the browser instead"));
        }
        return 1;
    };

    log(false, QStringLiteral("asked"));
    if (d.running && !d.running())
        return failed(QStringLiteral("no server answers on this account's channel"),
                      o.notRunningText);

    const QString question = target(o.print, d.booth && d.booth());
    // The internet link takes a moment to come up after a start: while it is
    // only "not yet", ask again rather than settle for this machine's address.
    QString url;
    for (int attempt = 0; attempt < kAttempts && url.isEmpty(); ++attempt) {
        if (attempt > 0 && d.pause) d.pause(kPauseMs);
        const Reply reply = d.ask ? d.ask(question) : Reply{};
        if (!reply.ok) {
            // The terminal is told what it always was; the log, a category,
            // whatever the channel's words were.
            const QString shown = reply.error.isEmpty()
                                      ? QStringLiteral("HTTP %1").arg(reply.httpStatus)
                                      : reply.error;
            const QString cause =
                reply.httpStatus == 0
                    ? QStringLiteral("the server could not be asked")
                    : QStringLiteral("the server answered HTTP %1").arg(reply.httpStatus);
            return failed(cause, QStringLiteral("Failed: %1\n").arg(shown));
        }
        url = reply.url;
        if (url.isEmpty() && !reply.pending) break;
    }
    if (url.isEmpty())
        return failed(QStringLiteral("the server made no link"),
                      QStringLiteral("No link could be made.\n"));
    if (o.print) {
        say(url + QLatin1Char('\n'));
        return 0;
    }
    if (d.open) d.open(url);
    log(false, QStringLiteral("gave the owner's link to the browser"));
    return 0;
}

/// A line of Qt's own (qWarning and the like, which Qt writes with the URL it
/// failed to hand over, e.g. "ShellExecute '<url>' failed") as --open-link's
/// log may keep it: none that holds a fragment, a key or a nonce; any address
/// masked. Empty: the line is not kept.
inline QString qtLineForLog(const QString& msg)
{
    if (msg.contains(QLatin1Char('#')) || msg.contains(QLatin1String("n="), Qt::CaseInsensitive) ||
        msg.contains(QLatin1String("k="), Qt::CaseInsensitive))
        return {};
    static const QRegularExpression url(QStringLiteral("[A-Za-z][A-Za-z0-9+.-]*://[^\\s'\"<>]+"));
    QString out = msg;
    out.replace(url, QStringLiteral("<url>"));
    return out;
}

/// The Qt message handler of an --open-link run, whose log file is its own:
/// Qt's lines go through qtLineForLog before they reach it. Its own lines
/// ("[OpenLink] ...") are written straight to the Logger and hold none of that.
inline void qtMessageHandler(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
    const QString line = qtLineForLog(msg);
    if (line.isEmpty()) return;
    switch (type) {
    case QtDebugMsg: Logger::debug(line); break;
    case QtInfoMsg: Logger::info(line); break;
    case QtWarningMsg: Logger::warning(line); break;
    default: Logger::error(line); break;
    }
}

} // namespace OwnerLinkOpen
