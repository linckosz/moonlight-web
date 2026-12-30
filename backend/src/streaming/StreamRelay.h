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

#include "FeedCodecNews.h"
#include "InputPolicy.h"

#include <QJsonObject>
#include <QObject>
#include <QWebSocketServer>
#include <QWebSocket>
#include <QSslConfiguration>
#include <QElapsedTimer>
#include <QTimer>

#include <atomic>
#include <memory>

class IMediaEngine;
class MicUplink;

class StreamRelay : public QObject
{
    Q_OBJECT

public:
    StreamRelay(IMediaEngine* engine, quint16 wsPort, const QSslConfiguration& sslConfig = {},
                QObject* parent = nullptr);
    ~StreamRelay() override;

    bool start();
    void stop();

    /// Notify the browser (over the WS) that its session was taken over by
    /// another device, just before stop() closes the socket. Flushed before
    /// returning, so the close that follows cannot drop it.
    void notifyClientTakenOver();

    /// Notify the browser (over the WS) that its device access was revoked,
    /// just before stop() closes the socket. Flushed before returning.
    void notifyClientRevoked();

    /// Notify an invited player (over the WS) that the owner ended the shared
    /// session, or any viewer that its stream was ended for it, just before
    /// stop(). Flushed before returning. @p detail: as RelayBase's.
    void notifyClientSessionEnded(const QJsonObject& detail = QJsonObject());

    /// Restrict what this session's client may send to the host. Set before
    /// start(), then on the relay's thread each time an owner moves this
    /// device's level. Mirrors RelayBase's, which this legacy relay does not
    /// inherit.
    void setInputPolicy(const InputMsg::Policy& policy);

    void setServerHost(const QString& host) { m_ServerHost = host; }
    void setHttpsPort(quint16 port) { m_HttpsPort = port; }

    /// Proxy path prefix ("/ws" default -> "/ws/stream"; "/ws1" -> "/ws1/stream").
    void setWsPath(const QString& path) { m_WsPath = path; }
    quint16 wsPort() const { return m_WsPort; }
    QString wsUrl() const;

    /// A WS client is attached (wss connects immediately, no ICE) — an active
    /// StreamRelay therefore means a live stream, used for take-over detection.
    bool isClientConnected() const { return m_WsClient != nullptr; }

    /// The session ended because a streaming browser's socket went, not the
    /// host or a stop (RelayBase::linkLost).
    bool linkLost() const { return m_LinkLost.load(); }

    /// The engine producing this session's media, for an explicit
    /// stopConnection() before cleanup.
    IMediaEngine* mediaEngine() const { return m_Shim; }

    /// Enable bidirectional text clipboard sync. Only called with true when
    /// the streamed host is this machine (the backend clipboard IS the host
    /// clipboard) — see ClipboardBridge. Must be called before the relay is
    /// moved to its dedicated thread (Session does, right after creation).
    void setClipboardEnabled(bool enabled);

    /// The viewer's microphone (MicUplink.h), already started: the page's
    /// binary messages on this socket are its frames. Set before the relay
    /// moves to its thread, like the clipboard; stopped with the relay.
    /// The viewer's microphone, as frames on the socket. Refused by the host
    /// under the running stream, the page is told on the socket (micoff).
    void setMicUplink(std::shared_ptr<MicUplink> mic);
    /// As RelayBase::revokeMic: the viewer's level no longer lets it send one.
    void revokeMic(const std::string& why);

signals:
    void sessionEnded();
    void clientConnected();
    void clientDisconnected();

private slots:
    void onVideoFrame(const QByteArray& data, int frameType, int frameNumber);
    void onAudioSample(const QByteArray& data);
    void onNewWsConnection();
    void onWsTextMessage(const QString& message);
    void onWsBinaryMessage(const QByteArray& message);
    void onWsDisconnected();

    void onShimConnectionStarted();
    void onShimConnectionFailed(const QString& error);
    void onShimConnectionTerminated(int errorCode);

private:
    /// Send an exit notice ("takeover" / "revoked") over the WS and flush it,
    /// so it reaches the browser ahead of the close that follows.
    void sendExitNotice(const char* type, const QJsonObject& detail = QJsonObject());

    /// Enable/disable WSS video fragmentation (same format as DataChannelRelay).
    /// When true, video frames are split into chunks with a 17-byte header
    /// matching the DataChannelRelay protocol, sent over the WebSocket with
    /// a 1-byte channel prefix.  This allows testing whether the green image
    /// bug is in SCTP transport or in the fragmentation/reassembly itself.
    /// Toggle this and the frontend WSS_FRAGMENTED flag together for comparison.
    void setVideoFragmentationEnabled(bool enabled) { m_UseVideoFragmentation = enabled; }
    bool isVideoFragmentationEnabled() const { return m_UseVideoFragmentation; }

    // Fragmentation constants — same values as DataChannelRelay
    static constexpr int kFragHeaderSize = 17;
    static constexpr int kMaxPayloadSize = 14000;

    /// Send a video frame using the DataChannelRelay fragmentation protocol
    /// but over the WebSocket.  Header: [frame_id:4][chunk_index:2][total_chunks:2]
    /// [is_keyframe:1][payload_size:4][backend_ts:4], then the chunk payload.
    /// Each WS binary message: [channel:1][frag_header:17][chunk_payload...].
    void sendVideoFragmentedWss(const QByteArray& data, bool isKeyframe);

    /// Send periodic stats (hostRtt + steady-clock reference) to the browser
    /// over the WS as text JSON, so the latency overlay works in WSS mode.
    void sendStats();

    IMediaEngine* m_Shim;
    QTimer* m_StatsTimer = nullptr;   // Periodic stats to the browser (500ms)
    QElapsedTimer m_IdrCooldownTimer; // Throttle browser IDR requests (300ms)
    QWebSocketServer* m_WsServer = nullptr;
    QWebSocket* m_WsClient = nullptr;
    FeedCodecNews m_FeedCodecNews;
    quint16 m_WsPort = 48001;
    QString m_ServerHost = "localhost";
    quint16 m_HttpsPort = 443;
    QString m_WsPath = QStringLiteral("/ws");
    bool m_Running = false;
    bool m_Stopping = false;
    bool m_StreamStarted = false;
    std::atomic<bool> m_LinkLost{false};
    // Bidirectional clipboard sync (only when the streamed host is this
    // machine). Written once on the main thread before the relay moves to
    // its dedicated thread.
    bool m_ClipboardEnabled = false;
    // Written before the move to the relay thread, and on it afterwards.
    InputMsg::Policy m_InputPolicy;
    /// Whether this session shares the host's clipboard, at its level now.
    bool clipboardOpen() const { return m_ClipboardEnabled && m_InputPolicy.unrestricted(); }
    /// A page's codec fallback, logged once in the relay's life.
    InputMsg::CodecFallbackLog m_CodecFallbackLog;
    std::shared_ptr<MicUplink> m_Mic;
    bool m_UseVideoFragmentation =
        false;              // WSS fragmentation OFF — full frames sent as single WS messages
    uint32_t m_FrameId = 0; // Monotonic frame ID for fragmentation
    QList<QByteArray> m_PendingVideoFrames;
    QList<QByteArray> m_PendingAudioFrames;
    int m_FrameCount = 0;
};
