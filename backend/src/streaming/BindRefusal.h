#pragma once

// How the host tells the browser that MW-BIND-v1 refused it, and what it reads
// from a hello that names no key. Pure rules, so they can be tested without a
// socket; SignalingServer applies them.
//
// A browser that cannot read its stored pairing key says so in its hello
// (key_id empty, and a reason taken from a fixed list). A session paired with a
// key refuses that hello at once, where it used to wait out its hello timeout.
// A session without a key accepts it as it accepts any hello, and signs
// nothing: that path does not change.
//
// Before closing on a refusal the host sends {"type":"bind_refused","why":…},
// with one of four fixed codes, so the page ends the launch with the right
// words instead of trying the next transport. Only for a session with a key:
// a session without one keeps the plain close, since nothing about a pairing
// was refused. Nothing in the message comes from the browser or names a key.

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace mw::bind {

/// Why the host refused, as the browser is told.
enum class Refusal
{
    None,     ///< nothing is said (not a pairing refusal, or no key)
    NoKey,    ///< the hello named no key: the browser cannot read its own
    OtherKey, ///< the hello named a key this session is not paired with
    NoHello,  ///< no hello came in time
    BadSig,   ///< the answer's signature failed
};

/// The code sent to the browser, or an empty string for None.
inline QString code(Refusal r)
{
    switch (r) {
    case Refusal::NoKey: return QStringLiteral("no_key");
    case Refusal::OtherKey: return QStringLiteral("other_key");
    case Refusal::NoHello: return QStringLiteral("no_hello");
    case Refusal::BadSig: return QStringLiteral("bad_sig");
    case Refusal::None: break;
    }
    return {};
}

/// Why a browser could not announce a key, as the host will write it: one word
/// of the page's fixed list, matched exactly, or "other". What the browser sent
/// is never written as it came.
inline QString helloWhy(const QString& said)
{
    static const QStringList known = {
        QStringLiteral("no_crypto"), QStringLiteral("store"), QStringLiteral("timeout"),
        QStringLiteral("loopback"),  QStringLiteral("error"),
    };
    return known.contains(said) ? said : QStringLiteral("other");
}

/// What a hello's key id means for a session. `keyed` is whether the session
/// is paired with a key; `expected` is that key's id.
inline Refusal forHello(bool keyed, const QString& claimed, const QString& expected)
{
    if (!keyed) return Refusal::None; // any hello: nothing is signed
    if (claimed.isEmpty()) return Refusal::NoKey;
    if (claimed != expected) return Refusal::OtherKey;
    return Refusal::None;
}

/// The message sent before the close, or an empty object when nothing is
/// sent: no code, or a session without a key.
inline QJsonObject message(bool keyed, Refusal r)
{
    if (!keyed || r == Refusal::None) return {};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("bind_refused")},
                       {QStringLiteral("why"), code(r)}};
}

} // namespace mw::bind
