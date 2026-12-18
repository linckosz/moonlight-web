/*
 * MoonlightWeb — native capture & encoding engine.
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

// The guests' shared feed on its local pipe: the header both ends read, and
// the queue that keeps a slow subscriber from ever holding the feed back.

#include "mw/native/FeedWire.h"
#include "native_test_framework.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

using namespace mw::native::feed;

namespace {

std::vector<uint8_t> frameBytes(uint32_t number, bool keyframe, size_t size = 32)
{
    Header h;
    h.kind = Kind::Frame;
    h.keyframe = keyframe;
    h.frameNumber = number;
    std::vector<uint8_t> payload(size, static_cast<uint8_t>(number));
    return message(h, payload.data(), payload.size());
}

uint32_t numberOf(const FreshestQueue::Item& item)
{
    Header h;
    decodeHeader(item.bytes.data(), item.bytes.size(), h);
    return h.frameNumber;
}

} // namespace

void run_feed_header_tests()
{
    SECTION("Feed wire — a header comes back as it went, stamps and all");
    {
        Header h;
        h.kind = Kind::Frame;
        h.keyframe = true;
        h.payloadSize = 123456;
        h.frameNumber = 0xfffffff0u; // the top bits, not only the low byte
        h.presentUs = 1234567890123LL;
        h.capturedUs = h.presentUs + 110;
        h.submittedUs = h.capturedUs + 5;
        h.convertedUs = h.submittedUs + 210;
        h.encodedUs = h.convertedUs + 3070;
        h.publishedUs = h.encodedUs + 40;
        uint8_t bytes[kHeaderSize] = {};
        encodeHeader(h, bytes);
        // Little-endian on every machine: the magic reads "MWF1".
        CHECK_EQ(std::string(reinterpret_cast<const char*>(bytes), 4), std::string("MWF1"));
        Header back;
        CHECK(decodeHeader(bytes, sizeof(bytes), back) == Parse::Ok);
        CHECK(back.kind == Kind::Frame);
        CHECK(back.keyframe);
        CHECK_EQ(back.payloadSize, 123456u);
        CHECK_EQ(back.frameNumber, 0xfffffff0u);
        CHECK_EQ(back.presentUs, h.presentUs);
        CHECK_EQ(back.capturedUs, h.capturedUs);
        CHECK_EQ(back.submittedUs, h.submittedUs);
        CHECK_EQ(back.convertedUs, h.convertedUs);
        CHECK_EQ(back.encodedUs, h.encodedUs);
        CHECK_EQ(back.publishedUs, h.publishedUs);
        // A negative stamp survives too (a clock read before its epoch).
        h.presentUs = -5;
        encodeHeader(h, bytes);
        CHECK(decodeHeader(bytes, sizeof(bytes), back) == Parse::Ok);
        CHECK_EQ(back.presentUs, int64_t(-5));
    }

    SECTION("Feed wire — too short reads on, anything else wrong closes the pipe");
    {
        Header h;
        h.kind = Kind::Control;
        uint8_t bytes[kHeaderSize] = {};
        encodeHeader(h, bytes);
        Header out;
        CHECK(decodeHeader(bytes, kHeaderSize - 1, out) == Parse::NeedMore);
        CHECK(decodeHeader(bytes, kHeaderSize, out) == Parse::Ok);
        CHECK(out.kind == Kind::Control);

        std::string why;
        uint8_t wrong[kHeaderSize];
        std::copy(bytes, bytes + kHeaderSize, wrong);
        wrong[0] ^= 0xff;
        CHECK(decodeHeader(wrong, kHeaderSize, out, &why) == Parse::Bad);
        CHECK_EQ(why, std::string("not the feed's magic"));

        std::copy(bytes, bytes + kHeaderSize, wrong);
        wrong[4] = 1; // version 1, before the sound
        CHECK(decodeHeader(wrong, kHeaderSize, out, &why) == Parse::Bad);
        CHECK_EQ(why, std::string("another version of the feed's wire"));

        std::copy(bytes, bytes + kHeaderSize, wrong);
        wrong[6] = 9; // no such kind
        CHECK(decodeHeader(wrong, kHeaderSize, out, &why) == Parse::Bad);

        std::copy(bytes, bytes + kHeaderSize, wrong);
        wrong[7] = 1; // a control message cannot be a keyframe
        CHECK(decodeHeader(wrong, kHeaderSize, out, &why) == Parse::Bad);

        Header huge;
        huge.payloadSize = kMaxPayload + 1;
        encodeHeader(huge, wrong);
        CHECK(decodeHeader(wrong, kHeaderSize, out, &why) == Parse::Bad);
        CHECK_EQ(why, std::string("a payload larger than any frame"));
    }

    SECTION("Feed wire — a message is its header and its payload, the size filled in");
    {
        Header h;
        h.kind = Kind::Frame;
        h.frameNumber = 7;
        h.payloadSize = 999; // whatever was set, the payload's own size wins
        const uint8_t payload[3] = {0, 0, 1};
        std::vector<uint8_t> m = message(h, payload, sizeof(payload));
        CHECK_EQ(m.size(), kHeaderSize + 3);
        Header back;
        CHECK(decodeHeader(m.data(), m.size(), back) == Parse::Ok);
        CHECK_EQ(back.payloadSize, 3u);
        CHECK_EQ(back.frameNumber, 7u);
        CHECK_EQ(m[kHeaderSize + 2], uint8_t(1));
    }

    SECTION("Feed queue — a delta waiting is replaced by the next one, a keyframe never");
    {
        FreshestQueue q;
        CHECK_EQ(q.pushFrame(frameBytes(10, true), true), 0);
        CHECK_EQ(q.pushFrame(frameBytes(11, false), false), 0);
        // The pipe still has not taken anything: 11 goes, 12 takes its place.
        CHECK_EQ(q.pushFrame(frameBytes(12, false), false), 1);
        CHECK_EQ(q.size(), 2u);
        CHECK_EQ(q.dropped(), int64_t(1));
        FreshestQueue::Item a = q.take();
        CHECK(a.keyframe);
        CHECK_EQ(numberOf(a), 10u);
        FreshestQueue::Item b = q.take();
        CHECK(!b.keyframe);
        CHECK_EQ(numberOf(b), 12u);
        CHECK(q.empty());
    }

    SECTION("Feed queue — a new keyframe replaces every picture still waiting");
    {
        FreshestQueue q;
        q.pushFrame(frameBytes(1, true), true);
        q.pushFrame(frameBytes(2, false), false);
        CHECK_EQ(q.pushFrame(frameBytes(3, true), true), 2);
        CHECK_EQ(q.size(), 1u);
        CHECK_EQ(numberOf(q.take()), 3u);
    }

    SECTION("Feed queue — control messages are never dropped, and keep their place");
    {
        FreshestQueue q;
        q.pushFrame(frameBytes(1, false), false);
        Header c;
        c.kind = Kind::Control;
        const std::string json = "{\"type\":\"cursor\"}";
        q.pushControl(message(c, reinterpret_cast<const uint8_t*>(json.data()), json.size()));
        // The delta after the control message is not the queue's last picture
        // to replace: the one before it stays, and so does the message.
        CHECK_EQ(q.pushFrame(frameBytes(2, false), false), 0);
        CHECK_EQ(q.pushFrame(frameBytes(3, false), false), 1);
        CHECK_EQ(q.size(), 3u);
        CHECK_EQ(numberOf(q.take()), 1u);
        CHECK(q.take().kind == Kind::Control);
        CHECK_EQ(numberOf(q.take()), 3u);
        // A keyframe clears the pictures, not the messages.
        q.pushFrame(frameBytes(4, false), false);
        q.pushControl(message(c, reinterpret_cast<const uint8_t*>(json.data()), json.size()));
        CHECK_EQ(q.pushFrame(frameBytes(5, true), true), 1);
        CHECK_EQ(q.size(), 2u);
        CHECK(q.take().kind == Kind::Control);
        CHECK_EQ(numberOf(q.take()), 5u);
    }

    SECTION("Feed wire - the pointer's position: only the latest waits");
    {
        FreshestQueue q;
        Header c;
        c.kind = Kind::Control;
        const auto bytesOf = [&c](const std::string& json) {
            return message(c, reinterpret_cast<const uint8_t*>(json.data()), json.size());
        };
        const auto textOf = [](const FreshestQueue::Item& item) {
            return std::string(item.bytes.begin() + kHeaderSize, item.bytes.end());
        };
        q.pushPosition(bytesOf("{\"x\":1}"));
        q.pushControl(bytesOf("{\"type\":\"cursorShape\"}"));
        q.pushPosition(bytesOf("{\"x\":2}"));
        q.pushPosition(bytesOf("{\"x\":3}"));
        // The shape stays; of the three positions only the last one is left,
        // after it.
        CHECK_EQ(q.size(), 2u);
        const FreshestQueue::Item shape = q.take();
        CHECK(shape.kind == Kind::Control && !shape.position);
        CHECK(textOf(shape) == "{\"type\":\"cursorShape\"}");
        const FreshestQueue::Item last = q.take();
        CHECK(last.kind == Kind::Control && last.position);
        CHECK(textOf(last) == "{\"x\":3}");
        // A keyframe keeps a waiting position, like any control message.
        q.pushPosition(bytesOf("{\"x\":4}"));
        CHECK_EQ(q.pushFrame(frameBytes(6, true), true), 0);
        CHECK_EQ(q.size(), 2u);
        CHECK(q.take().position);
    }

    SECTION("Feed wire — an audio packet: an Opus size, a known frame size, never a keyframe");
    {
        const auto audioHeader = [](uint32_t size, uint32_t samples, bool keyframe) {
            Header h;
            h.kind = Kind::Audio;
            h.payloadSize = size;
            h.frameNumber = samples;
            h.keyframe = keyframe;
            std::vector<uint8_t> bytes(kHeaderSize);
            encodeHeader(h, bytes.data());
            return bytes;
        };
        Header out;
        std::string why;
        for (uint32_t samples : {240u, 480u, 960u}) {
            CHECK(decodeHeader(audioHeader(120, samples, false).data(), kHeaderSize, out) ==
                  Parse::Ok);
            CHECK(out.kind == Kind::Audio);
            CHECK_EQ(out.frameNumber, samples);
            CHECK_EQ(out.payloadSize, 120u);
        }
        CHECK(decodeHeader(audioHeader(kMaxAudioPayload, 480, false).data(), kHeaderSize, out) ==
              Parse::Ok);
        // No packet, or more than one network packet: refused.
        CHECK(decodeHeader(audioHeader(0, 480, false).data(), kHeaderSize, out, &why) ==
              Parse::Bad);
        CHECK_EQ(why, std::string("an audio packet of no Opus size"));
        CHECK(decodeHeader(audioHeader(kMaxAudioPayload + 1, 480, false).data(), kHeaderSize, out,
                           &why) == Parse::Bad);
        // A frame size the feed never encodes: refused.
        for (uint32_t samples : {0u, 120u, 241u, 1920u, 0xffffffffu}) {
            CHECK(decodeHeader(audioHeader(120, samples, false).data(), kHeaderSize, out, &why) ==
                  Parse::Bad);
            CHECK_EQ(why, std::string("an audio frame of no known size"));
        }
        CHECK(decodeHeader(audioHeader(120, 480, true).data(), kHeaderSize, out, &why) ==
              Parse::Bad);
        // The header alone is not the packet: read on for its payload.
        CHECK(decodeHeader(audioHeader(120, 480, false).data(), kHeaderSize - 1, out) ==
              Parse::NeedMore);
        CHECK(!isAudioFrameSamples(0) && isAudioFrameSamples(960));
    }

    SECTION(
        "Feed queue — the sound is never replaced by a picture, and waits no more than its bound");
    {
        const auto audioBytes = [](uint8_t mark) {
            Header h;
            h.kind = Kind::Audio;
            h.frameNumber = 480;
            const uint8_t payload[2] = {mark, mark};
            return message(h, payload, sizeof(payload));
        };
        const auto markOf = [](const FreshestQueue::Item& item) { return item.bytes[kHeaderSize]; };

        FreshestQueue q;
        q.pushFrame(frameBytes(1, false), false);
        CHECK_EQ(q.pushAudio(audioBytes(1)), 0);
        // The delta behind the sound is still the last picture waiting: the
        // next one replaces it, and the sound stays.
        CHECK_EQ(q.pushFrame(frameBytes(2, false), false), 1);
        CHECK_EQ(q.size(), 2u);
        // A keyframe drops the pictures, not the sound.
        q.pushAudio(audioBytes(2));
        CHECK_EQ(q.pushFrame(frameBytes(3, true), true), 1);
        CHECK_EQ(q.size(), 3u);
        FreshestQueue::Item first = q.take();
        CHECK(first.kind == Kind::Audio);
        CHECK_EQ(markOf(first), uint8_t(1));
        FreshestQueue::Item second = q.take();
        CHECK(second.kind == Kind::Audio);
        CHECK_EQ(markOf(second), uint8_t(2));
        CHECK_EQ(numberOf(q.take()), 3u);
        CHECK(q.empty());

        // In order, and the oldest goes first past the bound.
        FreshestQueue slow;
        int dropped = 0;
        for (int i = 0; i < int(FreshestQueue::kMaxAudioWaitPackets) + 5; ++i)
            dropped += slow.pushAudio(audioBytes(uint8_t(i)));
        CHECK_EQ(dropped, 5);
        CHECK_EQ(slow.audioDropped(), int64_t(5));
        CHECK_EQ(slow.dropped(), int64_t(0));
        CHECK_EQ(slow.size(), FreshestQueue::kMaxAudioWaitPackets);
        for (uint8_t expect = 5; !slow.empty(); ++expect) {
            const FreshestQueue::Item item = slow.take();
            CHECK_EQ(markOf(item), expect);
        }

        // A control message keeps its place among the sound.
        FreshestQueue mixed;
        Header c;
        c.kind = Kind::Control;
        const std::string json = "{}";
        mixed.pushAudio(audioBytes(7));
        mixed.pushControl(message(c, reinterpret_cast<const uint8_t*>(json.data()), json.size()));
        mixed.pushAudio(audioBytes(8));
        CHECK(mixed.take().kind == Kind::Audio);
        CHECK(mixed.take().kind == Kind::Control);
        CHECK_EQ(markOf(mixed.take()), uint8_t(8));
    }
}
