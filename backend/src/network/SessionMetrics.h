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

#include <QJsonObject>
#include <QObject>
#include <QString>

class QNetworkAccessManager;

/**
 * Counts streaming sessions, in aggregate, for the project's own planning.
 *
 * Why it exists
 * -------------
 * The version census (UpdateChecker) says which builds are alive. It says
 * nothing about how they are used, so "is 720p still worth supporting?", "did
 * AV1 take off?", "how long does a session actually last?" have no data behind
 * them. This reports the SHAPE of a session — never who ran it or what they
 * ran.
 *
 * What is sent
 * ------------
 * Resolution, frame rate, negotiated codec, HDR/4:4:4 flags, a bitrate band,
 * the backend family, the transport asked for, whether the viewer was on the LAN
 * or the internet, a coarse device class, whether it was the owner or an
 * invited player, and — when it ends — how long it lasted, the path it went
 * over (udp | tcp | ws) and how many rungs of the chain failed before it (0-4).
 *
 * What is NOT sent, ever
 * ----------------------
 * No host name, host UUID, account, session token or pairing identity; no
 * application or game id; no address (the receiving end runs the values through
 * an allowlist and lets Umami hash address+UA behind a daily-rotating salt,
 * which is the whole reason it reports there rather than into a table of ours).
 * Deliberately nothing free-form: every field is a number or a token this file
 * chose. See deploy/powerdns/mw-proxy/session.go for the receiving half.
 *
 * When it stays quiet
 * -------------------
 * Reporting stops the moment the machine opts out (settings key
 * "session_metrics_enabled", the switch on the Settings page, or
 * MW_NO_TELEMETRY in the environment), and it never starts at all unless the
 * build carries MW_DOMAIN + MW_PDNS_TOKEN — so a self-built binary never phones
 * our infrastructure whatever its settings say.
 *
 * No consent is asked for it, because there is none to ask for: nothing above
 * identifies a person, so what is owed is the disclosure on the Settings page
 * and that switch. AppSettings.h holds the whole argument, and the consent
 * machinery, dormant, for the day a field changes it.
 *
 * It is never load-bearing: every report is fire-and-forget, a failure is
 * dropped without a retry, and nothing about a stream depends on the answer.
 */
class SessionMetrics : public QObject
{
    Q_OBJECT
public:
    /// One session's shape. Defaults are the "unknown" values the receiving
    /// end buckets away, so a partially-filled Facts is always safe to send.
    struct Facts
    {
        int height = 0;      ///< stream height in pixels
        int fps = 0;         ///< requested frame rate
        int bitrateKbps = 0; ///< requested bitrate; bucketed server-side
        bool hdr = false;
        bool yuv444 = false;
        QString codec;     ///< NEGOTIATED codec: h264 | hevc | av1
        QString backend;   ///< gamestream | wolf | multiseat | gfe
        QString transport; ///< webrtc-dc-udp | webrtc-media-tcp | wss | …
        QString net;       ///< loopback | private | tunnel | public
        QString client;    ///< desktop | mobile | tablet | tv
        QString kind;      ///< owner | player
        QString via;       ///< udp | tcp | ws, or empty: sent at the end only
        int failed = 0;    ///< rungs that failed before this one, 0-4: end only
    };

    /// enabled: this machine has not opted out
    /// (AppSettings::sessionMetricsAllowed()). Even when true, nothing is sent
    /// unless the build carries the credentials.
    explicit SessionMetrics(QString version, bool enabled, QObject* parent = nullptr);

    /// Whether anything will actually be sent. Callers do not need to check —
    /// every report is a no-op when this is false — it is for logging.
    bool active() const { return !m_url.isEmpty(); }

    /// Apply the switch without a restart: the moment someone turns it off in
    /// the UI, the next session must already be uncounted. Re-derives the
    /// endpoint, so an opt-out still wins on a build that carries credentials.
    void setEnabled(bool enabled);

    /// A session reached the point of carrying a picture.
    void reportStart(const Facts& facts);
    /// That session is over, after @p seconds. Only call it for a session whose
    /// start was reported, or the two counts stop matching.
    void reportEnd(const Facts& facts, int seconds);
    /// A launch never got there. @p httpCode is the status the browser was told.
    void reportFailure(const Facts& facts, int httpCode);

    /// Coarse device class from a browser User-Agent: desktop | mobile | tablet
    /// | tv. The header itself never leaves this process — only this token does.
    static QString clientClass(const QString& userAgent);

    /// What only the end report adds: "via" (udp | tcp | ws, or empty) and
    /// "failed" (0-4), whatever Facts holds.
    static QJsonObject endFields(const Facts& facts);

    /// The build's OS and architecture as the censuses name them (windows |
    /// macos | linux, x64 | arm64): compile-time tokens, never QSysInfo's names.
    /// The error reports (server/ErrorReports.h) send the same ones.
    static QString platformToken();
    static QString archToken();

signals:
    /// Emitted by reportEnd / reportFailure whether or not the census reports:
    /// the error reports (server/ErrorReports.h) send at the same two moments,
    /// under their own switch.
    void sessionEnded(const SessionMetrics::Facts& facts, int seconds);
    void sessionFailed(const SessionMetrics::Facts& facts, int httpCode);

private:
    void post(const char* event, const Facts& facts, const QString& extraKey, int extraValue);

    QString m_version;
    QString m_url;   ///< empty = reporting off, for any of the reasons above
    QString m_token; ///< the same restricted key the DNS/update paths present
    QNetworkAccessManager* m_nam;
};
