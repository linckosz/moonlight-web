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
#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QJsonObject>
#include <QJsonDocument>
#include <functional>

/// One group of a Windows token: its SID as text, and its attributes as the
/// token states them (SE_GROUP_ENABLED, SE_GROUP_USE_FOR_DENY_ONLY, …).
struct TokenGroup
{
    QString sid;
    quint32 attributes = 0;
};

/// Who asked over the local channel, as the server's end of the channel read it
/// (LocalChannel.cpp): the caller's own token on Windows, taken from the pipe
/// once per connection. Facts only; RequestGuard::localCallerVerdict decides.
/// Nothing in it comes from what the caller wrote, nor from its process ID.
struct LocalCaller
{
    bool readable = false;     ///< false: nothing below could be read
    QString sid;               ///< the account, as LocalChannel's sidText() writes it
    QList<TokenGroup> groups;  ///< every group of the token, with its attributes
    quint32 integrityRid = 0;  ///< the token's mandatory level (SECURITY_MANDATORY_*_RID)
    bool appContainer = false; ///< an AppContainer token
    bool restricted = false;   ///< a restricted token (IsTokenRestricted)
    qint64 uid = -1;           ///< elsewhere: the socket peer's account, read by the kernel
};

/// An account of this machine, as its system names it: a SID in text on
/// Windows, a uid elsewhere. Nobody (no SID, uid -1) when it is not known.
struct MachineAccount
{
    QString sid;
    qint64 uid = -1;
};

struct HttpRequest
{
    QString method;
    QString path;
    QMap<QString, QString> headers;
    QMap<QString, QString> queryParams;
    // The query's keys given more than once, decoded as queryParams's are:
    // queryParams keeps the last of them. Read where a repeated key must count
    // as no key at all (an icon's names, HttpServer::personaliseForAppIcon).
    QSet<QString> repeatedQueryKeys;
    // The header names (lowercase) given on more than one line: headers keeps
    // the last of them (RequestGuard::proxiedHttpsOnLoopback).
    QSet<QString> repeatedHeaders;
    QMap<QString, QString> pathParams;
    QByteArray body;
    QString clientAddress;      // Populated by HttpServer from socket peer
    quint16 clientPort = 0;     // That peer's port, and our own end of the
    QString serverAddress;      // connection: the address and port the socket
    quint16 serverPort = 0;     // was accepted on, and whether it speaks TLS.
    bool serverTls = false;     // Set by HttpServer from the socket alone; 0
                                // and empty off a socket (tunnel, local channel).
    bool isLocal = false;       // Populated by HttpServer: loopback peer OR a valid
                                // host-key session (browser on the host machine
                                // reaching us through the public domain) OR a LAN
                                // session that unlocked the remote admin password.
                                // Gates all "localhost only" admin functionality.
    bool isHostMachine = false; // Same, minus the password unlock: the caller
                                // really is the host machine. Only for actions
                                // that need the local desktop (setup wizard,
                                // Sunshine install), not for admin rights.
    bool adminLocked = false;   // Launched with --noadmin: isLocal is false for
                                // everyone, and the host machine is trusted to
                                // stream (isHostMachine) without administering.
    bool boothShare = false;    // Under --noadmin, share_in_booth_mode lets the
                                // one streaming invite guests (issue #40).
    bool multiSession = false;  // multi_session_enabled (issue #68): a device
                                // signed in joins someone else's stream instead
                                // of ending it. Never on plain HTTP.
    bool isThisMachine = false; // Asked from this machine itself: loopback under
                                // a local name with no proxy, or the local
                                // channel. Unlike isHostMachine, never a host-key
                                // session reaching us over the public domain.
    bool hostTrusted = false;   // The Host header names this machine (loopback,
                                // a LAN address, an mDNS name, or our domain) —
                                // false means we were reached under someone
                                // else's name, e.g. a third-party tunnel.
    bool viaTunnel = false;     // Carried in over a rendezvous control tunnel rather
                                // than accepted on a socket. Set by HttpServer, never
                                // by anything a caller sends. It is what the local
                                // exemption is refused on (§4.3), and it also tells a
                                // handler that this browser has no HTTP route here —
                                // which rules out the transports that need one.
    QByteArray tunnelKey;       // On the tunnel: the P-256 key (SPKI DER) its hello
                                // presented and its offer was signed over. A session
                                // bound to another key is refused on it
                                // (HttpServer::tunnelKeyRefused). Empty off the tunnel.
    QByteArray tlsSpki;         // On a TLS socket: the SubjectPublicKeyInfo (DER) of
                                // the certificate THIS connection was served, set by
                                // HttpServer at the handshake. What the host key vouches
                                // for (MW-TLS-v1) and a PIN is bound to (MW-PIN-v1).
                                // Empty on plain HTTP and on the tunnel.
    bool malformed = false;     // The request line/headers could not be trusted —
                                // set when the percent-decoded path carries
                                // control characters (CR/LF smuggled in as
                                // %0d/%0a), when the request line holds one, when
                                // the method is not a word of capitals, or when a
                                // header's name or value holds one (a tab apart in
                                // a value). Answered with 400 and never routed.
    bool lanHttp = false;       // Arrived on plain HTTP from a device listed in
                                // lan_http_clients (issue #42, server/LanHttp.h),
                                // set by HttpServer alone. Its only key is the
                                // mw_lan_http cookie, read where this is true and
                                // nowhere else; isLocal, isHostMachine and
                                // hostTrusted are false whatever else holds.
    QString lanHttpHost;        // With lanHttp: the Host it asked under, validated
                                // (LanHttp::validatedHost), "192.168.1.10:8080".
    bool localChannel = false;  // Asked over the local channel by a program of this
                                // install (server/LocalChannel.h), set by HttpServer
                                // alone: the tray of a server that runs as a service.

    // With localChannel, set by the channel's server end and never from the
    // wire: who asked, as that end read it (LocalChannel.cpp);
    LocalCaller localCaller;
    // whether the channel was opened to the people signed in at this PC (a service);
    bool localChannelService = false;
    // and who asked, for the log alone (process and image), never part of a decision.
    QString localCallerLabel;
};

struct HttpResponse
{
    int statusCode = 200;
    QString contentType;
    QMap<QString, QString> headers;
    QByteArray body;

    static HttpResponse json(const QJsonObject& obj, int status = 200);
    static HttpResponse text(const QString& text, int status = 200);
    static HttpResponse error(int status, const QString& message);
};

// Async route callback — handler calls this when response is ready
using ResponseCallback = std::function<void(HttpResponse)>;
