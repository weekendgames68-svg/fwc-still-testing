#pragma once
// Minimal, dependency-free reader for the GDR2 replay format (.gdr2).
// Format reference: https://github.com/maxnut/GDReplayFormat (version 2 of the format).
//
// Layout (all integers are LEB128 varints unless noted):
//   "GDR" (3 raw bytes) | version | inputTag(string)
//   author(string) | description(string)
//   duration(float32, big-endian) | gameVersion | framerate(float64, big-endian)
//   seed | coins | ldm(bool) | platformer(bool)
//   botName(string) | botVersion | levelId | levelName(string)
//   extensionSize | extension bytes
//   deathCount | deaths (delta encoded)
//   inputCount | p1InputCount
//   inputs: all P1 inputs, then all P2 inputs; each = packed varint (+ optional extension)
//     non-platformer: packed = (frameDelta << 1) | down
//     platformer:     packed = (frameDelta << 3) | (button << 1) | down
//   strings are varint-length-prefixed.

#include <cstdint>
#include <cstring>
#include <algorithm>
#include <span>
#include <string>
#include <vector>

namespace fwc {

struct Input {
    uint64_t frame = 0;
    uint8_t button = 1;   // 1 = jump, 2 = left, 3 = right
    bool player2 = false;
    bool down = false;
};

struct Macro {
    int version = 0;
    std::string inputTag;
    std::string author;
    std::string description;
    float duration = 0.f;
    int64_t gameVersion = 0;
    double framerate = 240.0;
    int64_t seed = 0;
    int64_t coins = 0;
    bool ldm = false;
    bool platformer = false;
    std::string botName;
    int64_t botVersion = 0;
    uint64_t levelId = 0;
    std::string levelName;
    std::vector<uint64_t> deaths;
    std::vector<Input> inputs; // sorted by frame (stable), P1/P2 interleaved
};

namespace detail {

class Reader {
public:
    explicit Reader(std::span<const uint8_t> d) : m_d(d) {}

    bool ok() const { return !m_failed; }
    bool empty() const { return m_pos >= m_d.size(); }
    size_t remaining() const { return m_d.size() - m_pos; }

    bool varint(uint64_t& out) {
        out = 0;
        for (int i = 0; i < 10; i++) {
            if (m_pos >= m_d.size()) return fail();
            uint8_t b = m_d[m_pos++];
            out |= uint64_t(b & 0x7F) << (7 * i);
            if (!(b & 0x80)) return true;
        }
        return fail(); // more than 10 bytes
    }

    // The format writes signed ints (e.g. seed) as sign-extended uint64 varints.
    bool varintSigned(int64_t& out) {
        uint64_t v;
        if (!varint(v)) return false;
        out = int64_t(v);
        return true;
    }

    bool boolean(bool& out) {
        uint64_t v;
        if (!varint(v)) return false;
        out = v != 0;
        return true;
    }

    bool string(std::string& out, size_t maxLen = 1u << 20) {
        uint64_t len;
        if (!varint(len)) return false;
        if (len > maxLen || len > remaining()) return fail();
        out.assign(reinterpret_cast<const char*>(m_d.data() + m_pos), size_t(len));
        m_pos += size_t(len);
        return true;
    }

    // Raw bytes written most-significant byte first (the format reverses little-endian memory).
    bool bigEndianFloat(float& out) {
        uint8_t b[4];
        if (!raw(b, 4)) return false;
        std::reverse(b, b + 4);
        std::memcpy(&out, b, 4);
        return true;
    }
    bool bigEndianDouble(double& out) {
        uint8_t b[8];
        if (!raw(b, 8)) return false;
        std::reverse(b, b + 8);
        std::memcpy(&out, b, 8);
        return true;
    }

    bool raw(uint8_t* dst, size_t n) {
        if (n > remaining()) return fail();
        std::memcpy(dst, m_d.data() + m_pos, n);
        m_pos += n;
        return true;
    }
    bool skip(uint64_t n) {
        if (n > remaining()) return fail();
        m_pos += size_t(n);
        return true;
    }

private:
    bool fail() { m_failed = true; return false; }
    std::span<const uint8_t> m_d;
    size_t m_pos = 0;
    bool m_failed = false;
};

} // namespace detail

// Returns true on success. On failure `err` describes what went wrong.
inline bool parseGdr2(std::span<const uint8_t> data, Macro& out, std::string& err) {
    using detail::Reader;
    out = Macro{};
    Reader r(data);

    uint8_t magic[3];
    if (!r.raw(magic, 3) || std::memcmp(magic, "GDR", 3) != 0) {
        err = "Not a GDR2 macro (missing \"GDR\" header). Old .gdr/JSON macros are not supported.";
        return false;
    }

    uint64_t u = 0;
    if (!r.varint(u)) { err = "Truncated header"; return false; }
    out.version = int(u);
    if (out.version < 2) { err = "Unsupported GDR version " + std::to_string(out.version); return false; }

    bool ok = r.string(out.inputTag) && r.string(out.author) && r.string(out.description)
        && r.bigEndianFloat(out.duration) && r.varintSigned(out.gameVersion)
        && r.bigEndianDouble(out.framerate) && r.varintSigned(out.seed) && r.varintSigned(out.coins)
        && r.boolean(out.ldm) && r.boolean(out.platformer)
        && r.string(out.botName) && r.varintSigned(out.botVersion)
        && r.varint(out.levelId) && r.string(out.levelName);
    if (!ok) { err = "Truncated or corrupt metadata"; return false; }
    if (!(out.framerate > 0.0) || out.framerate > 1e6) { err = "Invalid framerate in macro"; return false; }

    uint64_t extSize;
    if (!r.varint(extSize) || !r.skip(extSize)) { err = "Invalid extension block"; return false; }

    uint64_t deathCount;
    if (!r.varint(deathCount) || deathCount > r.remaining()) { err = "Invalid death list"; return false; }
    uint64_t acc = 0;
    for (uint64_t i = 0; i < deathCount; i++) {
        uint64_t d;
        if (!r.varint(d)) { err = "Truncated death list"; return false; }
        acc += d;
        out.deaths.push_back(acc);
    }

    uint64_t total, p1;
    if (!r.varint(total) || !r.varint(p1)) { err = "Truncated input header"; return false; }
    if (total > r.remaining() || p1 > total) { err = "Invalid input counts"; return false; }

    const bool hasInputExt = !out.inputTag.empty();
    out.inputs.reserve(size_t(total));
    uint64_t prev = 0;
    for (uint64_t i = 0; i < total; i++) {
        if (i == p1) prev = 0; // frame deltas restart for the player 2 block
        uint64_t packed;
        if (!r.varint(packed)) { err = "Truncated input list"; return false; }
        Input in;
        if (out.platformer) {
            in.frame = prev + (packed >> 3);
            in.button = uint8_t((packed >> 1) & 3);
            in.down = packed & 1;
        } else {
            in.frame = prev + (packed >> 1);
            in.button = 1;
            in.down = packed & 1;
        }
        in.player2 = i >= p1;
        prev = in.frame;
        if (hasInputExt) {
            uint64_t es;
            if (!r.varint(es) || !r.skip(es)) { err = "Invalid input extension"; return false; }
        }
        out.inputs.push_back(in);
    }

    std::stable_sort(out.inputs.begin(), out.inputs.end(),
        [](Input const& a, Input const& b) { return a.frame < b.frame; });
    return true;
}

} // namespace fwc
