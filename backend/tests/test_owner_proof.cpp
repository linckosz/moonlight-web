/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The sharing board's proof that it is the browser its session was paired with
 * (OwnerProof): a signature by the session's pairing key over a challenge the
 * host drew for that session, single use, short-lived, and good for one action
 * on one row only.
 */
#include "test_framework.h"

#include "common/PairingCrypto.h"
#include "server/OwnerProof.h"

#include <QJsonObject>
#include <QString>

namespace {

const QString kHostId = QStringLiteral("host-key-id");

struct Browser
{
    QByteArray pem;
    QByteArray spki;
};

Browser newBrowser()
{
    Browser b;
    b.pem = PairingCrypto::generatePrivateKeyPem();
    b.spki = PairingCrypto::publicKeySpkiFromPrivatePem(b.pem);
    return b;
}

QJsonObject proofFor(const Browser& b, const QByteArray& nonce, const QString& action, int slot,
                     const QString& hostId = kHostId)
{
    const QByteArray sig =
        PairingCrypto::sign(b.pem, OwnerProof::message(hostId, nonce, action, slot));
    QJsonObject p;
    p[QStringLiteral("nonce")] = QString::fromLatin1(nonce.toBase64());
    p[QStringLiteral("sig")] = QString::fromLatin1(sig.toBase64());
    return p;
}

} // namespace

void run_owner_proof_tests()
{
    using R = OwnerProof::Result;
    const qint64 t0 = 1'000'000;

    SECTION("owner proof — the signed bytes, as the page builds them");
    // The same vector is pinned in frontend/test/shareOwnerProof.test.js.
    CHECK_EQ(
        QString::fromLatin1(OwnerProof::message(QStringLiteral("H"), QByteArray("\x01\x02\x03", 3),
                                                QStringLiteral("activate"), 2)
                                .toHex()),
        QStringLiteral("00000016"
                       "4d572d42494e442d76317c73686172652d6f776e6572"
                       "0000000148"
                       "00000003010203"
                       "000000086163746976617465"
                       "0000000132"));

    SECTION("owner proof — the paired browser's signature opens the row, once");
    {
        OwnerProof proofs;
        const Browser b = newBrowser();
        CHECK(!b.spki.isEmpty());
        const QByteArray nonce = proofs.issue(QStringLiteral("S"), t0);
        CHECK_EQ(nonce.size(), 32);
        const QJsonObject p = proofFor(b, nonce, QStringLiteral("activate"), 2);
        CHECK(proofs.check(QStringLiteral("S"), b.spki, kHostId, QStringLiteral("activate"), 2, p,
                           t0 + 10) == R::Ok);
        // Spent: the same proof never opens it again.
        CHECK(proofs.check(QStringLiteral("S"), b.spki, kHostId, QStringLiteral("activate"), 2, p,
                           t0 + 20) == R::Refused);
        CHECK_EQ(proofs.pendingCount(), 0);
    }

    SECTION("owner proof — another key, session, action, row or host is refused");
    {
        OwnerProof proofs;
        const Browser b = newBrowser();
        const Browser other = newBrowser();
        const QString s = QStringLiteral("S");
        const QString act = QStringLiteral("credentials");
        auto fresh = [&]() { return proofs.issue(s, t0); };

        // Signed by a key the session was not paired with.
        CHECK(proofs.check(s, b.spki, kHostId, act, 3, proofFor(other, fresh(), act, 3), t0) ==
              R::Refused);
        // The challenge of another session.
        {
            const QByteArray n = proofs.issue(QStringLiteral("T"), t0);
            CHECK(proofs.check(s, b.spki, kHostId, act, 3, proofFor(b, n, act, 3), t0) ==
                  R::Refused);
        }
        // Signed for another action, another row, another host.
        CHECK(proofs.check(s, b.spki, kHostId, act, 3,
                           proofFor(b, fresh(), QStringLiteral("activate"), 3), t0) == R::Refused);
        CHECK(proofs.check(s, b.spki, kHostId, act, 3, proofFor(b, fresh(), act, 4), t0) ==
              R::Refused);
        CHECK(proofs.check(s, b.spki, kHostId, act, 3,
                           proofFor(b, fresh(), act, 3, QStringLiteral("elsewhere")),
                           t0) == R::Refused);
        // A nonce the host never drew.
        CHECK(proofs.check(s, b.spki, kHostId, act, 3,
                           proofFor(b, PairingCrypto::generateNonce(), act, 3), t0) == R::Refused);
        // A signature with one byte changed.
        {
            QJsonObject p = proofFor(b, fresh(), act, 3);
            QByteArray sig =
                QByteArray::fromBase64(p.value(QStringLiteral("sig")).toString().toLatin1());
            sig[5] = static_cast<char>(sig[5] ^ 0x01);
            p[QStringLiteral("sig")] = QString::fromLatin1(sig.toBase64());
            CHECK(proofs.check(s, b.spki, kHostId, act, 3, p, t0) == R::Refused);
        }
        // No session at all.
        CHECK(proofs.issue(QString(), t0).isEmpty());
        CHECK(proofs.check(QString(), b.spki, kHostId, act, 3, proofFor(b, fresh(), act, 3), t0) ==
              R::Refused);
        // The right one still works after all that.
        CHECK(proofs.check(s, b.spki, kHostId, act, 3, proofFor(b, fresh(), act, 3), t0) == R::Ok);
    }

    SECTION("owner proof — a request without one is told so, not counted");
    {
        OwnerProof proofs;
        const Browser b = newBrowser();
        const QString s = QStringLiteral("S");
        CHECK(proofs.check(s, b.spki, kHostId, QStringLiteral("activate"), 2, QJsonObject(), t0) ==
              R::Missing);
        QJsonObject half;
        half[QStringLiteral("nonce")] = QString::fromLatin1(proofs.issue(s, t0).toBase64());
        CHECK(proofs.check(s, b.spki, kHostId, QStringLiteral("activate"), 2, half, t0) ==
              R::Missing);
    }

    SECTION("owner proof — a challenge waits two minutes, no longer");
    {
        OwnerProof proofs;
        const Browser b = newBrowser();
        const QString s = QStringLiteral("S");
        const QString act = QStringLiteral("permissions");
        const QByteArray late = proofs.issue(s, t0);
        CHECK(proofs.check(s, b.spki, kHostId, act, 2, proofFor(b, late, act, 2),
                           t0 + OwnerProof::kLifetimeMs) == R::Refused);
        const QByteArray onTime = proofs.issue(s, t0);
        CHECK(proofs.check(s, b.spki, kHostId, act, 2, proofFor(b, onTime, act, 2),
                           t0 + OwnerProof::kLifetimeMs - 1) == R::Ok);
    }

    SECTION("owner proof — one session's challenges never push out another's");
    {
        OwnerProof proofs;
        const Browser b = newBrowser();
        const QString act = QStringLiteral("activate");

        // A session past its share retires its own oldest.
        const QByteArray first = proofs.issue(QStringLiteral("S"), t0);
        QByteArray last;
        for (int i = 0; i < OwnerProof::kPerSession; ++i)
            last = proofs.issue(QStringLiteral("S"), t0);
        CHECK_EQ(proofs.pendingCount(), OwnerProof::kPerSession);
        CHECK(proofs.check(QStringLiteral("S"), b.spki, kHostId, act, 2, proofFor(b, first, act, 2),
                           t0) == R::Refused);
        CHECK(proofs.check(QStringLiteral("S"), b.spki, kHostId, act, 2, proofFor(b, last, act, 2),
                           t0) == R::Ok);

        // The store full: a newcomer is refused, nobody is evicted for it.
        OwnerProof full;
        const QByteArray keep = full.issue(QStringLiteral("victim"), t0);
        for (int i = 1; i < OwnerProof::kTotal; ++i)
            CHECK(!full.issue(QStringLiteral("s%1").arg(i), t0).isEmpty());
        CHECK_EQ(full.pendingCount(), OwnerProof::kTotal);
        CHECK(full.issue(QStringLiteral("newcomer"), t0).isEmpty());
        CHECK(full.check(QStringLiteral("victim"), b.spki, kHostId, act, 2,
                         proofFor(b, keep, act, 2), t0) == R::Ok);
        // Room again once they expire.
        CHECK(!full.issue(QStringLiteral("newcomer"), t0 + OwnerProof::kLifetimeMs).isEmpty());
    }

    // ── Joining someone's stream (issue #68) ─────────────────────────────────
    // The label and the action keep the names 0.5.0's stream PIN signed under.

    SECTION("booth proof — the signed bytes, as the page builds them");
    // The same vector is pinned in frontend/test/shareOwnerProof.test.js.
    CHECK_EQ(QString::fromLatin1(
                 OwnerProof::boothMessage(QStringLiteral("H"), QByteArray("\x01\x02\x03", 3),
                                          QStringLiteral("booth_join"), QStringLiteral("U"))
                     .toHex()),
             QStringLiteral("00000010"
                            "4d572d42494e442d76317c626f6f7468"
                            "0000000148"
                            "00000003010203"
                            "0000000a626f6f74685f6a6f696e"
                            "0000000155"));
    // Sending a device away signs its seat too, last.
    CHECK_EQ(QString::fromLatin1(OwnerProof::boothMessage(QStringLiteral("H"),
                                                          QByteArray("\x01\x02\x03", 3),
                                                          QStringLiteral("joined_send_away"),
                                                          QStringLiteral("U"), QStringLiteral("8"))
                                     .toHex()),
             QStringLiteral("00000010"
                            "4d572d42494e442d76317c626f6f7468"
                            "0000000148"
                            "00000003010203"
                            "000000106a6f696e65645f73656e645f61776179"
                            "0000000155"
                            "0000000138"));

    SECTION("booth proof — one action on one host's stream, once, and never a board's");
    {
        OwnerProof proofs;
        const Browser b = newBrowser();
        const Browser other = newBrowser();
        const QString s = QStringLiteral("S");
        const QString host = QStringLiteral("host-uuid-A");
        auto fresh = [&]() { return proofs.issue(s, t0); };
        auto signBooth = [&](const Browser& by, const QByteArray& nonce, const QString& action,
                             const QString& onHost, const QString& hostId = kHostId) {
            const QByteArray sig = PairingCrypto::sign(
                by.pem, OwnerProof::boothMessage(hostId, nonce, action, onHost));
            QJsonObject p;
            p[QStringLiteral("nonce")] = QString::fromLatin1(nonce.toBase64());
            p[QStringLiteral("sig")] = QString::fromLatin1(sig.toBase64());
            return p;
        };

        {
            const QString act = QStringLiteral("booth_join");
            CHECK(OwnerProof::isBoothAction(act));
            const QJsonObject p = signBooth(b, fresh(), act, host);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, p, t0) == R::Ok);
            // Spent.
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, p, t0) == R::Refused);
        }
        // The stream PIN's other actions of 0.5.0 are gone: none is signed for.
        for (const char* gone : {"booth_takeover", "booth_pin_read", "booth_pin_new"}) {
            const QString act = QString::fromLatin1(gone);
            CHECK(!OwnerProof::isBoothAction(act));
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, signBooth(b, fresh(), act, host),
                                    t0) == R::Refused);
        }
        // A proof made for another action (a launch, a Stop) never stands for
        // a join, even under this label.
        for (const char* other : {"launch", "stop", "stop-session"})
            CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), host,
                                    signBooth(b, fresh(), QString::fromLatin1(other), host),
                                    t0) == R::Refused);
        // The level of the devices that join a booth's stream: its own action,
        // bound to its host, and neither it nor a join stands for the other.
        {
            const QString act = QStringLiteral("joined_level");
            CHECK(OwnerProof::isBoothAction(act));
            const QJsonObject p = signBooth(b, fresh(), act, host);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, p, t0) == R::Ok);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, p, t0) == R::Refused);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host,
                                    signBooth(b, fresh(), QStringLiteral("booth_join"), host),
                                    t0) == R::Refused);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), host,
                                    signBooth(b, fresh(), act, host), t0) == R::Refused);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host,
                                    signBooth(b, fresh(), act, QStringLiteral("other-host")),
                                    t0) == R::Refused);
            // Refused, and spent all the same: the same proof never holds after.
            const QJsonObject wrongHost = signBooth(b, fresh(), act, QStringLiteral("other-host"));
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, wrongHost, t0) == R::Refused);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, QStringLiteral("other-host"),
                                    wrongHost, t0) == R::Refused);
        }
        // Sending a device away: its own action, signed for one seat on one
        // host, once; a proof for one seat never stands for another.
        {
            const QString act = QStringLiteral("joined_send_away");
            CHECK(OwnerProof::isBoothAction(act));
            auto signSeat = [&](const QByteArray& nonce, const QString& seat,
                                const QString& onHost = QStringLiteral("host-uuid-A")) {
                const QByteArray sig = PairingCrypto::sign(
                    b.pem, OwnerProof::boothMessage(kHostId, nonce, act, onHost, seat));
                QJsonObject p;
                p[QStringLiteral("nonce")] = QString::fromLatin1(nonce.toBase64());
                p[QStringLiteral("sig")] = QString::fromLatin1(sig.toBase64());
                return p;
            };
            const QString eight = QStringLiteral("8");
            const QJsonObject p = signSeat(fresh(), eight);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, p, t0, eight) == R::Ok);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, p, t0, eight) == R::Refused);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, signSeat(fresh(), eight), t0,
                                    QStringLiteral("9")) == R::Refused);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host,
                                    signSeat(fresh(), eight, QStringLiteral("host-uuid-B")), t0,
                                    eight) == R::Refused);
            // Never without its seat, and no other action takes one.
            CHECK(proofs.checkBooth(s, b.spki, kHostId, act, host, signBooth(b, fresh(), act, host),
                                    t0) == R::Refused);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("joined_level"), host,
                                    signSeat(fresh(), eight), t0, eight) == R::Refused);
            CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("joined_level"), host,
                                    signBooth(b, fresh(), QStringLiteral("joined_level"), host), t0,
                                    eight) == R::Refused);
            // Another browser's key.
            CHECK(proofs.checkBooth(s, other.spki, kHostId, act, host, signSeat(fresh(), eight), t0,
                                    eight) == R::Refused);
        }
        // An action of the board's is no booth action, and the label keeps them
        // apart both ways: a board proof never opens a booth action, and the
        // reverse.
        CHECK(!OwnerProof::isBoothAction(QStringLiteral("activate")));
        CHECK(!OwnerProof::isBoothAction(QString()));
        CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("activate"), host,
                                signBooth(b, fresh(), QStringLiteral("activate"), host),
                                t0) == R::Refused);
        CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), host,
                                proofFor(b, fresh(), QStringLiteral("booth_join"), 0),
                                t0) == R::Refused);
        CHECK(proofs.check(s, b.spki, kHostId, QStringLiteral("booth_join"), 0,
                           signBooth(b, fresh(), QStringLiteral("booth_join"), QStringLiteral("0")),
                           t0) == R::Refused);
        // Another host, another host key, another browser.
        CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), host,
                                signBooth(b, fresh(), QStringLiteral("booth_join"),
                                          QStringLiteral("host-uuid-B")),
                                t0) == R::Refused);
        CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), host,
                                signBooth(b, fresh(), QStringLiteral("booth_join"), host,
                                          QStringLiteral("elsewhere")),
                                t0) == R::Refused);
        CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), host,
                                signBooth(other, fresh(), QStringLiteral("booth_join"), host),
                                t0) == R::Refused);
        // No host named: nothing to bind to.
        CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), QString(),
                                signBooth(b, fresh(), QStringLiteral("booth_join"), QString()),
                                t0) == R::Refused);
        // Missing is told as such, and spends nothing.
        CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), host,
                                QJsonObject(), t0) == R::Missing);
        // The right one still works after all that.
        CHECK(proofs.checkBooth(s, b.spki, kHostId, QStringLiteral("booth_join"), host,
                                signBooth(b, fresh(), QStringLiteral("booth_join"), host),
                                t0) == R::Ok);
    }

    SECTION("booth proof — a session with no pairing key is refused, not waved through");
    {
        OwnerProof proofs;
        const Browser b = newBrowser();
        const QString s = QStringLiteral("S");
        const QString host = QStringLiteral("host-uuid-A");
        // Whatever it sends: nothing, or a proof signed by some key.
        CHECK(proofs.checkBooth(s, QByteArray(), kHostId, QStringLiteral("booth_join"), host,
                                QJsonObject(), t0) == R::NoKey);
        const QByteArray nonce = proofs.issue(s, t0);
        const QByteArray sig = PairingCrypto::sign(
            b.pem, OwnerProof::boothMessage(kHostId, nonce, QStringLiteral("booth_join"), host));
        QJsonObject p;
        p[QStringLiteral("nonce")] = QString::fromLatin1(nonce.toBase64());
        p[QStringLiteral("sig")] = QString::fromLatin1(sig.toBase64());
        CHECK(proofs.checkBooth(s, QByteArray(), kHostId, QStringLiteral("booth_join"), host, p,
                                t0) == R::NoKey);
        // ...and the challenge it presented is spent all the same.
        CHECK_EQ(proofs.pendingCount(), 0);
        // The board's proof keeps its rule: no key there is the caller's to decide.
        CHECK(proofs.check(s, QByteArray(), kHostId, QStringLiteral("activate"), 2, QJsonObject(),
                           t0) == R::Missing);
    }
}
