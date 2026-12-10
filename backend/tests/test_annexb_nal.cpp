/*
 * MoonlightWeb — Backend TNR. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */

/**
 * An H.264 access unit split into its NAL units for the RTP packetizer
 * (AnnexBNal.h): 3- and 4-byte start codes in the same unit, trailing zeros,
 * empty units, a start code cut at the very end, nothing before the first
 * start code. Every read must stay inside the buffer: the inputs below are
 * heap copies of exactly their own size, so ASan sees any read past the end.
 */

#include "../src/streaming/AnnexBNal.h"

#include "test_framework.h"

#include <memory>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;

/// The units of a length-prefixed buffer, read back.
std::vector<Bytes> unitsOf(const std::vector<std::byte>& out)
{
    std::vector<Bytes> units;
    size_t i = 0;
    while (i + 4 <= out.size()) {
        const size_t length =
            (static_cast<size_t>(out[i]) << 24) | (static_cast<size_t>(out[i + 1]) << 16) |
            (static_cast<size_t>(out[i + 2]) << 8) | static_cast<size_t>(out[i + 3]);
        i += 4;
        if (i + length > out.size()) return {}; // malformed: the test fails on the count
        Bytes unit;
        for (size_t k = 0; k < length; ++k)
            unit.push_back(static_cast<uint8_t>(out[i + k]));
        units.push_back(unit);
        i += length;
    }
    return i == out.size() ? units : std::vector<Bytes>{};
}

/// Runs the split on an exact-size heap copy of `in`.
size_t split(const Bytes& in, std::vector<std::byte>& out)
{
    std::unique_ptr<uint8_t[]> exact(new uint8_t[in.empty() ? 1 : in.size()]);
    for (size_t k = 0; k < in.size(); ++k)
        exact[k] = in[k];
    return AnnexBNal::toLengthPrefixed(in.empty() ? nullptr : exact.get(), in.size(), out);
}

void mixedStartCodes()
{
    // SPS, PPS behind 4-byte codes; an IDR slice behind a 4-byte code, its
    // second slice behind a 3-byte code (as x264 writes it).
    const Bytes sps{0x67, 0x64, 0x00, 0x2a, 0xac};
    const Bytes pps{0x68, 0xee, 0x3c, 0x80};
    const Bytes idr1{0x65, 0x88, 0x84, 0x21, 0xa0};
    const Bytes idr2{0x65, 0x00, 0x22, 0x10, 0x07};
    Bytes au{0, 0, 0, 1};
    au.insert(au.end(), sps.begin(), sps.end());
    au.insert(au.end(), {0, 0, 0, 1});
    au.insert(au.end(), pps.begin(), pps.end());
    au.insert(au.end(), {0, 0, 0, 1});
    au.insert(au.end(), idr1.begin(), idr1.end());
    au.insert(au.end(), {0, 0, 1});
    au.insert(au.end(), idr2.begin(), idr2.end());

    std::vector<std::byte> out;
    CHECK(split(au, out) == 4);
    const auto units = unitsOf(out);
    CHECK(units.size() == 4);
    if (units.size() == 4) {
        CHECK(units[0] == sps);
        CHECK(units[1] == pps);
        CHECK(units[2] == idr1);
        CHECK(units[3] == idr2); // its own unit, not glued to idr1
    }
}

void onlyShortStartCodes()
{
    const Bytes a{0x41, 0x9a, 0x02};
    const Bytes b{0x01, 0x9e, 0x11};
    Bytes au{0, 0, 1};
    au.insert(au.end(), a.begin(), a.end());
    au.insert(au.end(), {0, 0, 1});
    au.insert(au.end(), b.begin(), b.end());
    std::vector<std::byte> out;
    CHECK(split(au, out) == 2);
    const auto units = unitsOf(out);
    CHECK(units.size() == 2 && units[0] == a && units[1] == b);
}

void trailingZerosAndEmptyUnits()
{
    // Trailing zero bytes before the next start code, and two start codes in a
    // row (an empty unit): neither becomes a unit.
    const Bytes a{0x65, 0x11, 0x22};
    Bytes au{0, 0, 0, 1};
    au.insert(au.end(), a.begin(), a.end());
    au.insert(au.end(), {0, 0, 0, 0, 0, 1});
    au.insert(au.end(), {0, 0, 1});
    au.insert(au.end(), {0x41, 0x33});
    std::vector<std::byte> out;
    CHECK(split(au, out) == 2);
    const auto units = unitsOf(out);
    CHECK(units.size() == 2 && units[0] == a && units[1] == Bytes({0x41, 0x33}));
}

void endsAtAStartCode()
{
    // The buffer ends right after a start code: no empty unit, no read past it.
    const Bytes a{0x65, 0x10};
    Bytes au{0, 0, 0, 1};
    au.insert(au.end(), a.begin(), a.end());
    au.insert(au.end(), {0, 0, 0, 1});
    std::vector<std::byte> out;
    CHECK(split(au, out) == 1);
    CHECK(unitsOf(out).size() == 1 && unitsOf(out)[0] == a);

    // A start code cut at the very end (00 00, then 00): trailing zeros.
    Bytes cut{0, 0, 1, 0x41, 0x55, 0, 0};
    CHECK(split(cut, out) == 1);
    CHECK(unitsOf(out).size() == 1 && unitsOf(out)[0] == Bytes({0x41, 0x55}));
    Bytes cut2{0, 0, 1, 0x41, 0x55, 0};
    CHECK(split(cut2, out) == 1);
    CHECK(unitsOf(out)[0] == Bytes({0x41, 0x55}));
}

void nothingToSend()
{
    std::vector<std::byte> out{std::byte{7}};
    CHECK(split({}, out) == 0);
    CHECK(out.empty()); // cleared, even when nothing is written
    CHECK(split({0, 0, 1}, out) == 0);
    CHECK(split({0, 0, 0, 1}, out) == 0);
    CHECK(split({0x65, 0x11, 0x22, 0x33}, out) == 0); // no start code at all
    CHECK(split({0, 0, 0, 0, 0, 0}, out) == 0);
    CHECK(AnnexBNal::toLengthPrefixed(nullptr, 16, out) == 0);
    // Bytes before the first start code are not a unit.
    CHECK(split({0x11, 0x22, 0, 0, 1, 0x41}, out) == 1);
    CHECK(unitsOf(out).size() == 1 && unitsOf(out)[0] == Bytes({0x41}));
}

void everyPrefixStaysInside()
{
    // Every prefix of a unit with both start code forms: whatever is cut, the
    // split never reads past the copy (ASan) and the output always parses.
    Bytes au{0, 0, 0, 1, 0x67, 0x42, 0, 0, 1, 0x68, 0xce,
             0, 0, 0, 1, 0x65, 0x88, 0, 0, 1, 0x65, 0x99};
    for (size_t n = 0; n <= au.size(); ++n) {
        const Bytes prefix(au.begin(), au.begin() + static_cast<long>(n));
        std::vector<std::byte> out;
        const size_t count = split(prefix, out);
        CHECK(unitsOf(out).size() == count);
    }
}

} // namespace

void run_annexb_nal_tests()
{
    mixedStartCodes();
    onlyShortStartCodes();
    trailingZerosAndEmptyUnits();
    endsAtAStartCode();
    nothingToSend();
    everyPrefixStaysInside();
}
