/*
 * MoonlightWeb — Backend TNR. Copyright (C) 2026 MoonlightWeb contributors.
 * GPLv3 — see repository LICENSE.
 */

/**
 * The viewer's microphone on the way in (MicRtp.h, MicJitter.h): the RTP the
 * browser sends told apart from its RTCP and read without trusting a length,
 * the answer's audio section read for what it promises, and the ring between
 * the network and the device kept short — primed before it plays, silent and
 * primed again when it runs dry, trimmed when it grows.
 */

#include "../src/streaming/MicCable.h"
#include "../src/streaming/MicJitter.h"
#include "../src/streaming/MicRtp.h"
#include "../src/streaming/MicUplink.h"

#include "test_framework.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace {

// A device that plays nothing: it says when it was opened and closed, and
// pulls what the ring holds when the test asks, as a sound card's thread would.
struct FakeOutput : mw::mic::IMicOutput
{
    struct Log
    {
        std::atomic<int> started{0};
        std::atomic<int> stopped{0};
        mw::mic::JitterRing* ring = nullptr;
    };
    explicit FakeOutput(std::shared_ptr<Log> log)
        : m_Log(std::move(log))
    {}
    bool start(mw::mic::JitterRing& ring, std::string&) override
    {
        m_Log->ring = &ring;
        ++m_Log->started;
        return true;
    }
    void stop() override
    {
        if (m_Log->ring) ++m_Log->stopped;
        m_Log->ring = nullptr;
    }
    std::string deviceName() const override { return "fake"; }
    std::shared_ptr<Log> m_Log;
};

// One frame of the WebSocket transport: 16-bit PCM, 480 samples of a tone.
std::vector<uint8_t> pcmFrame(uint16_t sequence)
{
    std::vector<uint8_t> f = {0x4D, 2, uint8_t(sequence >> 8), uint8_t(sequence & 0xFF)};
    for (int i = 0; i < 480; ++i) {
        const int16_t v = (i % 2) ? 8000 : -8000;
        f.push_back(uint8_t(v & 0xFF));
        f.push_back(uint8_t((v >> 8) & 0xFF));
    }
    return f;
}

} // namespace

namespace {

std::vector<uint8_t> rtp(uint16_t seq, uint8_t pt = 111, size_t payload = 4)
{
    std::vector<uint8_t> p = {
        0x80, pt, uint8_t(seq >> 8), uint8_t(seq), 0, 0, 0x03, 0xC0, 0x12, 0x34, 0x56, 0x78};
    for (size_t i = 0; i < payload; ++i)
        p.push_back(uint8_t(0xA0 + i));
    return p;
}

} // namespace

void run_mic_uplink_tests()
{
    SECTION("MicRtp — a plain packet");
    {
        const auto p = rtp(0x1234);
        mw::mic::RtpPacket out;
        CHECK(mw::mic::parseRtp(p.data(), p.size(), out));
        CHECK_EQ(out.payloadType, 111);
        CHECK_EQ(out.sequence, 0x1234);
        CHECK_EQ(out.timestamp, 0x3C0u);
        CHECK_EQ(out.ssrc, 0x12345678u);
        CHECK_EQ(out.payloadSize, 4u);
        CHECK_EQ(out.payload[0], 0xA0);
    }

    SECTION("MicRtp — RTCP is never taken for RTP");
    {
        // Receiver report (201) and NACK feedback (205), as Chrome sends them
        // on the same track: libdatachannel hands both to onMessage.
        const uint8_t rr[] = {0x81, 201, 0x00, 0x07, 0, 0, 0, 1, 0, 0, 0, 2};
        const uint8_t fb[] = {0x81, 205, 0x00, 0x03, 0, 0, 0, 1, 0, 0, 0, 2};
        mw::mic::RtpPacket out;
        CHECK(mw::mic::isRtcp(rr, sizeof rr));
        CHECK(mw::mic::isRtcp(fb, sizeof fb));
        CHECK(!mw::mic::parseRtp(rr, sizeof rr, out));
        CHECK(!mw::mic::parseRtp(fb, sizeof fb, out));
        // A marker bit on PT 111 is 0xEF: still RTP.
        auto marked = rtp(1);
        marked[1] = 0x80 | 111;
        CHECK(!mw::mic::isRtcp(marked.data(), marked.size()));
        CHECK(mw::mic::parseRtp(marked.data(), marked.size(), out));
        CHECK_EQ(out.payloadType, 111);
    }

    SECTION("MicRtp — CSRCs, an extension and padding are stepped over");
    {
        auto p = rtp(7, 111, 0);
        p[0] = 0x80 | 0x20 | 0x10 | 0x01; // padding, extension, one CSRC
        const uint8_t csrc[] = {0xCA, 0xFE, 0xBA, 0xBE};
        const uint8_t ext[] = {0xBE, 0xDE, 0x00, 0x01, 0x10, 0xFF, 0x00, 0x00};
        p.insert(p.end(), csrc, csrc + 4);
        p.insert(p.end(), ext, ext + 8);
        p.push_back(0x42); // the payload
        p.push_back(0x00);
        p.push_back(0x02); // two bytes of padding
        mw::mic::RtpPacket out;
        CHECK(mw::mic::parseRtp(p.data(), p.size(), out));
        CHECK_EQ(out.payloadSize, 1u);
        CHECK_EQ(out.payload[0], 0x42);
    }

    SECTION("MicRtp — lengths that do not add up are refused");
    {
        mw::mic::RtpPacket out;
        const auto p = rtp(1);
        CHECK(!mw::mic::parseRtp(p.data(), 11, out)); // shorter than a header
        auto v1 = rtp(1);
        v1[0] = 0x40; // version 1
        CHECK(!mw::mic::parseRtp(v1.data(), v1.size(), out));
        auto csrc = rtp(1, 111, 0);
        csrc[0] = 0x8F; // fifteen CSRCs, none present
        CHECK(!mw::mic::parseRtp(csrc.data(), csrc.size(), out));
        auto ext = rtp(1, 111, 4);
        ext[0] = 0x90;
        ext[14] = 0xFF; // an extension far longer than the packet
        CHECK(!mw::mic::parseRtp(ext.data(), ext.size(), out));
        auto pad = rtp(1, 111, 2);
        pad[0] = 0xA0;
        pad.back() = 9; // more padding than payload
        CHECK(!mw::mic::parseRtp(pad.data(), pad.size(), out));
        CHECK(!mw::mic::parseRtp(nullptr, 0, out));
    }

    SECTION("MicRtp — sequence deltas wrap");
    {
        CHECK_EQ(mw::mic::sequenceDelta(10, 11), 1);
        CHECK_EQ(mw::mic::sequenceDelta(10, 10), 0);
        CHECK_EQ(mw::mic::sequenceDelta(10, 9), -1);
        CHECK_EQ(mw::mic::sequenceDelta(65535, 0), 1);
        CHECK_EQ(mw::mic::sequenceDelta(65534, 2), 4);
        CHECK_EQ(mw::mic::sequenceDelta(2, 65534), -4);
    }

    SECTION("MicRtp — the answer's audio section");
    {
        const std::string head = "v=0\r\no=- 1 2 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n";
        const std::string video = "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=mid:video\r\na=recvonly\r\n";
        const std::string sends = "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=mid:audio\r\na=sendrecv\r\n"
                                  "a=msid:- t\r\na=ssrc:42 cname:x\r\n";
        const std::string mute = "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=mid:audio\r\na=recvonly\r\n";
        const std::string bare = "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=mid:audio\r\na=sendrecv\r\n";

        auto a = mw::mic::readAudioAnswer(head + video + sends);
        CHECK(a.found && a.sends && a.hasSsrc);
        a = mw::mic::readAudioAnswer(head + mute + video);
        CHECK(a.found && !a.sends);
        a = mw::mic::readAudioAnswer(head + bare);
        CHECK(a.found && a.sends && !a.hasSsrc);
        // Another section's lines are not the audio section's.
        const std::string videoSsrc =
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=mid:video\r\na=sendrecv\r\na=ssrc:7 cname:y\r\n";
        a = mw::mic::readAudioAnswer(head + mute + videoSsrc);
        CHECK(a.found && !a.sends && !a.hasSsrc);
        CHECK(!mw::mic::readAudioAnswer(head + video).found);
    }

    SECTION("MicRtp — the WebSocket transport's frames");
    {
        mw::mic::MicFrame f;
        const uint8_t opus[] = {0x4D, 1, 0x12, 0x34, 0xAA, 0xBB, 0xCC};
        CHECK(mw::mic::parseMicFrame(opus, sizeof opus, f));
        CHECK(f.codec == mw::mic::MicCodec::Opus);
        CHECK_EQ(f.sequence, 0x1234);
        CHECK_EQ(f.payloadSize, 3u);
        CHECK_EQ(f.payload[0], 0xAA);
        const uint8_t pcm[] = {0x4D, 2, 0, 1, 0x00, 0x40, 0x00, 0xC0};
        CHECK(mw::mic::parseMicFrame(pcm, sizeof pcm, f));
        CHECK(f.codec == mw::mic::MicCodec::Pcm16);
        CHECK_EQ(f.payloadSize, 4u);
        // Not a frame: another tag, an unknown codec, no payload, PCM cut
        // through a sample.
        const uint8_t tag[] = {0x7B, 1, 0, 0, 1};
        const uint8_t codec[] = {0x4D, 9, 0, 0, 1};
        const uint8_t empty[] = {0x4D, 1, 0, 0};
        const uint8_t odd[] = {0x4D, 2, 0, 0, 1, 2, 3};
        CHECK(!mw::mic::parseMicFrame(tag, sizeof tag, f));
        CHECK(!mw::mic::parseMicFrame(codec, sizeof codec, f));
        CHECK(!mw::mic::parseMicFrame(empty, sizeof empty, f));
        CHECK(!mw::mic::parseMicFrame(odd, sizeof odd, f));
        CHECK(!mw::mic::parseMicFrame(nullptr, 0, f));

        // The longest frame taken is 120 ms of PCM; one sample more is refused
        // before the server grows a buffer to it.
        std::vector<uint8_t> big(mw::mic::kMicFrameHeader + mw::mic::kMicFrameMaxPayload, 0);
        big[0] = 0x4D;
        big[1] = 2;
        CHECK(mw::mic::parseMicFrame(big.data(), big.size(), f));
        big.resize(big.size() + 2);
        CHECK(!mw::mic::parseMicFrame(big.data(), big.size(), f));
        big[1] = 1; // Opus as well
        CHECK(!mw::mic::parseMicFrame(big.data(), big.size(), f));
    }

    SECTION("MicUplink — the session's gate");
    {
        const std::string owner = MicUplink::senderRefusal(MicSender::Owner, true, true, false);
        const std::string invited =
            MicUplink::senderRefusal(MicSender::InvitedPlayer, true, true, false);
        CHECK(owner.empty());
        CHECK(MicUplink::refusal(true, owner, true).empty());
        // A remote host would never hear it, whoever asks.
        CHECK(!MicUplink::refusal(false, owner, true).empty());
        CHECK(!MicUplink::refusal(false, invited, true).empty());
        // An invited player never sends one, even to this machine.
        CHECK(!MicUplink::refusal(true, invited, true).empty());
        CHECK(MicUplink::refusal(true, invited, true) != MicUplink::refusal(false, owner, true));
        // The administrator refused them all (issue #69): the owner on this
        // machine too, and said as the host's own reason, not as another one.
        CHECK(!MicUplink::refusal(true, owner, false).empty());
        CHECK(MicUplink::refusal(true, owner, false) != MicUplink::refusal(false, owner, true));
        CHECK(MicUplink::refusal(true, owner, false) != MicUplink::refusal(true, invited, true));
        CHECK(MicUplink::refusal(false, invited, false) == MicUplink::refusal(true, owner, false));
    }

    SECTION("MicUplink — who may send one: the owner, a device that joined, never a link");
    {
        const auto sender = [](MicSender who, bool pad, bool kbm, bool plainHttp = false) {
            return MicUplink::senderRefusal(who, pad, kbm, plainHttp);
        };
        // The owner, from a session that may send everything, as before.
        CHECK(sender(MicSender::Owner, true, true).empty());
        CHECK(!sender(MicSender::Owner, true, false).empty());
        CHECK(!sender(MicSender::Owner, false, true).empty());
        CHECK(!sender(MicSender::Owner, true, true, true).empty());

        // A device that joined the owner's stream: at every level that drives
        // something — the pad (gamer), the keyboard and mouse (desktop), both
        // (full, the only level in admin mode).
        CHECK(sender(MicSender::JoinedDevice, true, false).empty());
        CHECK(sender(MicSender::JoinedDevice, false, true).empty());
        CHECK(sender(MicSender::JoinedDevice, true, true).empty());
        // Never at the level that only watches, and never on plain HTTP.
        CHECK(sender(MicSender::JoinedDevice, false, false) == MicUplink::kOnlyWatches);
        CHECK(!sender(MicSender::JoinedDevice, true, true, true).empty());
        CHECK(!sender(MicSender::JoinedDevice, true, false, true).empty());

        // An invitation's guest: never, whatever the owner ticked for them.
        for (const bool pad : {false, true})
            for (const bool kbm : {false, true})
                for (const bool http : {false, true})
                    CHECK(sender(MicSender::InvitedPlayer, pad, kbm, http) ==
                          MicUplink::kInvitedPlayer);
        // A value no config can give reads as an invited player.
        CHECK(sender(static_cast<MicSender>(7), true, true) == MicUplink::kInvitedPlayer);

        // In admin mode a joined device is at full: on this machine, with the
        // administrator's yes, it is granted one, as the owner is.
        const std::string joinedFull = sender(MicSender::JoinedDevice, true, true);
        CHECK(MicUplink::refusal(true, joinedFull, true).empty());
        // The administrator's no and a remote host come first, as for the owner.
        CHECK(MicUplink::refusal(true, joinedFull, false) == MicUplink::kRefusedByHost);
        CHECK(!MicUplink::refusal(false, joinedFull, true).empty());
        // Watching only, its own reason.
        CHECK(MicUplink::refusal(true, sender(MicSender::JoinedDevice, false, false), true) ==
              MicUplink::kOnlyWatches);
    }

    SECTION("MicUplink — a level that only watches takes this stream's away, not another's");
    {
        auto logA = std::make_shared<FakeOutput::Log>();
        auto logB = std::make_shared<FakeOutput::Log>();
        auto owners = std::make_shared<MicUplink>(
            "", [logA](const std::string&) { return std::make_unique<FakeOutput>(logA); });
        auto joined = std::make_shared<MicUplink>(
            "", [logB](const std::string&) { return std::make_unique<FakeOutput>(logB); });
        std::string why;
        CHECK(owners->start(why));
        CHECK(joined->start(why));
        int toldA = 0, toldB = 0;
        std::string toldWhy;
        owners->setOnRevoked([&](const std::string&) { ++toldA; });
        joined->setOnRevoked([&](const std::string& w) {
            ++toldB;
            toldWhy = w;
        });
        // Both play while the joined device may send one.
        mw::mic::JitterRing* ringB = logB->ring;
        auto first = pcmFrame(1);
        joined->onSocketFrame(first.data(), first.size());
        CHECK(ringB != nullptr && ringB->stats().pushed == 480u);

        // The owner moves the joined device to watching only: what the worker
        // does with that setPolicy (StreamWorkerMain, Session::applyInputPolicy).
        const std::string now =
            MicUplink::senderRefusal(MicSender::JoinedDevice, false, false, false);
        CHECK(!now.empty());
        joined->revoke(now);
        CHECK(joined->revoked());
        CHECK_EQ(logB->stopped.load(), 1);
        CHECK_EQ(toldB, 1);
        CHECK(toldWhy == MicUplink::kOnlyWatches);
        // Kept for a page whose channel opens after (RelayBase::sendMicOffIfRevoked).
        CHECK(joined->revokedWhy() == MicUplink::kOnlyWatches);
        // The owner's own microphone plays on.
        CHECK(!owners->revoked());
        CHECK_EQ(logA->stopped.load(), 0);
        CHECK_EQ(toldA, 0);
        CHECK(owners->revokedWhy().empty());
        auto f = pcmFrame(1);
        owners->onSocketFrame(f.data(), f.size());
        CHECK(logA->ring != nullptr && logA->ring->stats().pushed == 480u);

        // What the joined page still sends is dropped unread, on either road.
        for (uint16_t seq = 2; seq < 20; ++seq) {
            auto g = pcmFrame(seq);
            joined->onSocketFrame(g.data(), g.size());
        }
        const auto packet = rtp(3);
        for (int i = 0; i < 10; ++i)
            joined->onPacket(packet.data(), packet.size());
        CHECK(ringB != nullptr && ringB->stats().pushed == 480u);
        CHECK(logB->ring == nullptr);

        // Back to a level that drives: nothing comes back to this stream.
        CHECK(MicUplink::senderRefusal(MicSender::JoinedDevice, true, true, false).empty());
        CHECK(!joined->start(why));
        CHECK_EQ(logB->started.load(), 1);
        CHECK(joined->revoked());
        // A second change down tells the page nothing more.
        joined->revoke(now);
        CHECK_EQ(toldB, 1);

        owners->stop();
        CHECK_EQ(logA->stopped.load(), 1);
    }

    SECTION("MicOutput — each session's feed into the Linux source has its own name");
    {
        CHECK(mw::mic::pipeWireFeedName(4242) == "moonlightweb_mic_feed.4242");
        CHECK(mw::mic::pipeWireFeedName(4242) != mw::mic::pipeWireFeedName(4243));
        // Never the source's own name, which the registry compares exactly.
        CHECK(mw::mic::pipeWireFeedName(1) != "moonlightweb_mic");
    }

    SECTION("MicUplink — refused under a running stream (issue #69)");
    {
        auto log = std::make_shared<FakeOutput::Log>();
        auto mic = std::make_shared<MicUplink>(
            "", [log](const std::string&) { return std::make_unique<FakeOutput>(log); });
        std::string told;
        int toldCount = 0;
        mic->setOnRevoked([&](const std::string& why) {
            told = why;
            ++toldCount;
        });
        std::string why;
        CHECK(mic->start(why));
        CHECK_EQ(log->started.load(), 1);

        // Granted: what arrives is played.
        auto f = pcmFrame(1);
        mic->onSocketFrame(f.data(), f.size());
        mw::mic::JitterRing* ring = log->ring;
        CHECK(ring != nullptr);
        const uint64_t before = ring ? ring->stats().pushed : 0;
        CHECK_EQ(before, 480u);

        // The administrator refuses: the device closes, the relay is told, once.
        CHECK_EQ(MicUplink::revokeAll(MicUplink::kRefusedByHost), 1);
        CHECK(mic->revoked());
        CHECK_EQ(log->stopped.load(), 1);
        CHECK_EQ(toldCount, 1);
        CHECK(told == MicUplink::kRefusedByHost);

        // A modified page keeps sending: nothing reaches the ring, on either road.
        for (uint16_t seq = 2; seq < 50; ++seq) {
            auto g = pcmFrame(seq);
            mic->onSocketFrame(g.data(), g.size());
        }
        const uint8_t rtp[] = {0x80, 111, 0x00, 0x02, 0, 0, 0, 0, 0, 0, 0, 1, 0xF8, 0xFF, 0xFE};
        for (int i = 0; i < 20; ++i)
            mic->onPacket(rtp, sizeof rtp);
        CHECK(ring != nullptr && ring->stats().pushed == before);
        CHECK(log->ring == nullptr);

        // Asked again: nothing more, and no second message to the page.
        CHECK_EQ(MicUplink::revokeAll(MicUplink::kRefusedByHost), 0);
        mic->revoke("again");
        CHECK_EQ(toldCount, 1);
        CHECK_EQ(log->stopped.load(), 1);
        // A revoked one does not open again.
        CHECK(!mic->start(why));
        CHECK(why == MicUplink::kRefusedByHost);
        CHECK_EQ(log->started.load(), 1);
    }

    SECTION("MicUplink — the host's word is a state, not an event");
    {
        auto log = std::make_shared<FakeOutput::Log>();
        const auto fake = [log](const std::string&) { return std::make_unique<FakeOutput>(log); };
        std::vector<bool> told;
        MicUplink::setHostStateElsewhere([&](bool allowed) { told.push_back(allowed); });

        // Started before the refusal: revoked by it.
        auto before = std::make_shared<MicUplink>("", fake);
        std::string why;
        CHECK(before->start(why));
        MicUplink::refuseAllByHost();
        CHECK(!MicUplink::hostAllows());
        CHECK(before->revoked());
        CHECK(told.size() == 1 && told[0] == false);

        // Started after it (the /start passed before the refusal, the
        // microphone opens after): refused all the same, no device opened.
        const int opened = log->started.load();
        auto after = std::make_shared<MicUplink>("", fake);
        CHECK(!after->start(why));
        CHECK(why == MicUplink::kRefusedByHost);
        CHECK_EQ(log->started.load(), opened);
        // Nor is anything read by one that would have been started.
        auto f = pcmFrame(1);
        after->onSocketFrame(f.data(), f.size());

        // A worker joining the pool after the refusal is given the state, and
        // starts nothing (what StreamWorkerMain does with micAllowed).
        MicUplink::applyHostState(false);
        auto inWorker = std::make_shared<MicUplink>("", fake);
        CHECK(!inWorker->start(why));

        // Allowed again: a NEW stream gets one; the revoked one stays revoked.
        MicUplink::allowAllByHost();
        CHECK(MicUplink::hostAllows());
        CHECK(told.size() == 2 && told[1] == true);
        CHECK(!before->start(why));
        CHECK(before->revoked());
        auto fresh = std::make_shared<MicUplink>("", fake);
        CHECK(fresh->start(why));
        CHECK_EQ(log->started.load(), opened + 1);
        fresh->stop();

        MicUplink::setHostStateElsewhere(nullptr);
        MicUplink::refuseAllByHost();
        CHECK(told.size() == 2);
        MicUplink::applyHostState(true); // as the other sections expect it
    }

    SECTION("MicCable — the cables Windows may play into, in order");
    {
        using mw::mic::cableRank;
        using mw::mic::kNotACable;
        CHECK_EQ(cableRank("CABLE Input (VB-Audio Virtual Cable)"), 0);
        CHECK_EQ(cableRank("CABLE-A Input (VB-Audio Cable A)"), 0);
        CHECK_EQ(cableRank("Hi-Fi Cable Input (VB-Audio Hi-Fi Cable)"), 0);
        CHECK_EQ(cableRank("cable input (vb-audio virtual cable)"), 0);
        // Steam's microphone cable hands its 48 kHz stereo side to its 44.1 kHz
        // mono side unconverted: a voice an octave low. Named, never automatic.
        CHECK_EQ(cableRank("Speakers (Steam Streaming Microphone)"), kNotACable);
        CHECK(mw::mic::isSteamMicrophone("Speakers (Steam Streaming Microphone)"));
        CHECK(!mw::mic::isSteamMicrophone("Speakers (Steam Streaming Speakers)"));
        CHECK(!mw::mic::isSteamMicrophone("CABLE Input (VB-Audio Virtual Cable)"));
        // VoiceMeeter mixes its inputs into the PC's speakers.
        CHECK_EQ(cableRank("VoiceMeeter Input (VB-Audio VoiceMeeter VAIO)"), kNotACable);
        CHECK_EQ(cableRank("VoiceMeeter Aux Input (VB-Audio VoiceMeeter AUX VAIO)"), kNotACable);
        // Sunshine captures it: the voice would come back.
        CHECK_EQ(cableRank("Speakers (Steam Streaming Speakers)"), kNotACable);
        // Real outputs, and a cable's capture side.
        CHECK_EQ(cableRank("Speakers (Realtek(R) Audio)"), kNotACable);
        CHECK_EQ(cableRank("M27Q (NVIDIA High Definition Audio)"), kNotACable);
        CHECK_EQ(cableRank("CABLE Output (VB-Audio Virtual Cable)"), kNotACable);
        CHECK_EQ(cableRank(""), kNotACable);
    }

    SECTION("MicCable — the admin's mic_device");
    {
        CHECK(mw::mic::wantsAutoDevice(""));
        CHECK(mw::mic::wantsAutoDevice("auto"));
        CHECK(mw::mic::wantsAutoDevice("AUTO"));
        CHECK(!mw::mic::wantsAutoDevice("CABLE-A Input"));
        CHECK(mw::mic::nameMatches("CABLE-A Input (VB-Audio Cable A)", "cable-a input"));
        CHECK(!mw::mic::nameMatches("CABLE-A Input (VB-Audio Cable A)", "CABLE-B"));
        CHECK(!mw::mic::nameMatches("anything", ""));
        // Named by the admin, Steam's cable is still taken.
        CHECK(mw::mic::nameMatches("Speakers (Steam Streaming Microphone)",
                                   "steam streaming microphone"));
    }

    SECTION("JitterRing — silent until primed, then plays in order");
    {
        mw::mic::JitterRing ring(4, 16);
        float out[4] = {9, 9, 9, 9};
        CHECK_EQ(ring.pull(out, 4), 0u);
        CHECK(out[0] == 0.0f && out[3] == 0.0f);
        const float a[3] = {1, 2, 3};
        ring.push(a, 3);
        CHECK_EQ(ring.pull(out, 2), 0u); // three held, four wanted before playing
        const float b[1] = {4};
        ring.push(b, 1);
        CHECK_EQ(ring.pull(out, 2), 2u);
        CHECK(out[0] == 1.0f && out[1] == 2.0f);
        CHECK_EQ(ring.size(), 2u);
    }

    SECTION("JitterRing — running dry goes silent and primes again");
    {
        mw::mic::JitterRing ring(2, 16);
        const float a[2] = {1, 2};
        ring.push(a, 2);
        float out[3];
        CHECK_EQ(ring.pull(out, 3), 2u);
        CHECK(out[0] == 1.0f && out[1] == 2.0f && out[2] == 0.0f);
        CHECK_EQ(ring.stats().underruns, 1u);
        const float b[1] = {5};
        ring.push(b, 1);
        CHECK_EQ(ring.pull(out, 1), 0u); // one held, two before playing again
        ring.push(b, 1);
        CHECK_EQ(ring.pull(out, 1), 1u);
    }

    SECTION("JitterRing — a backlog is trimmed to the target, oldest first");
    {
        mw::mic::JitterRing ring(4, 8);
        std::vector<float> burst(9);
        for (size_t i = 0; i < burst.size(); ++i)
            burst[i] = float(i);
        ring.push(burst.data(), burst.size()); // one past the cap
        CHECK_EQ(ring.size(), 4u);
        CHECK_EQ(ring.stats().trims, 1u);
        CHECK_EQ(ring.stats().trimmed, 5u);
        float out[4];
        CHECK_EQ(ring.pull(out, 4), 4u);
        CHECK(out[0] == 5.0f && out[3] == 8.0f); // the newest four kept

        // A burst far longer than the ring never holds more than the cap.
        std::vector<float> flood(1000, 1.0f);
        ring.push(flood.data(), flood.size());
        CHECK(ring.size() <= 8u);
    }
}
