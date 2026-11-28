#include "macro_formats.hpp"
#include "gdr/json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace MacroFormats {
namespace {

using json = nlohmann::json;

struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

constexpr size_t kMaxInflateBytes = 128u * 1024u * 1024u;
constexpr uint8_t kTCMHeader[16] = {
    0x9f, 0x88, 0x89, 0x84, 0x9f, 0x3b, 0x1d, 0xd8,
    0xcc, 0xa1, 0x86, 0x8a, 0x88, 0x99, 0x84, 0x00
};

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool endsWith(std::string_view value, std::string_view suffix) {
    return value.size() >= suffix.size() &&
        value.substr(value.size() - suffix.size()) == suffix;
}

bool hasMagic(std::vector<uint8_t> const& data, std::string_view magic) {
    return data.size() >= magic.size() &&
        std::equal(magic.begin(), magic.end(), data.begin());
}

double normalizeFps(double raw) {
    if (!std::isfinite(raw) || raw <= 0.0 || raw > 1000000.0) {
        return 240.0;
    }
    double rounded = std::round(raw);
    if (rounded >= 1.0 && std::abs(raw - rounded) < 0.01) {
        return rounded;
    }
    return raw;
}

int sanitizeButton(int button) {
    return (button >= 1 && button <= 3) ? button : 1;
}

std::optional<double> parseDoubleStrict(std::string const& s) {
    if (s.empty()) return std::nullopt;
    char* endPtr = nullptr;
    double val = std::strtod(s.c_str(), &endPtr);
    if (endPtr == s.c_str()) return std::nullopt;
    while (*endPtr && std::isspace(static_cast<unsigned char>(*endPtr))) ++endPtr;
    if (*endPtr != '\0' || !std::isfinite(val)) return std::nullopt;
    return val;
}

std::optional<int64_t> parseInt64Strict(std::string const& s) {
    if (s.empty()) return std::nullopt;
    char* endPtr = nullptr;
    long long val = std::strtoll(s.c_str(), &endPtr, 10);
    if (endPtr == s.c_str()) return std::nullopt;
    while (*endPtr && std::isspace(static_cast<unsigned char>(*endPtr))) ++endPtr;
    if (*endPtr != '\0') return std::nullopt;
    return static_cast<int64_t>(val);
}

std::vector<std::string> splitLines(std::string const& text) {
    std::vector<std::string> lines;
    std::string line;
    std::istringstream ss(text);
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

void addWarningOnce(ParsedMacro& macro, std::string const& msg) {
    if (std::find(macro.warnings.begin(), macro.warnings.end(), msg) == macro.warnings.end()) {
        macro.warnings.push_back(msg);
    }
}

class ByteReader {
public:
    explicit ByteReader(std::vector<uint8_t> const& data, size_t offset = 0)
        : m_data(data), m_pos(offset) {}

    size_t position() const { return m_pos; }
    size_t size() const { return m_data.size(); }
    size_t remaining() const { return m_pos <= m_data.size() ? m_data.size() - m_pos : 0; }
    bool eof() const { return m_pos >= m_data.size(); }

    void seek(size_t pos) {
        if (pos > m_data.size()) throw FormatError("Unexpected end of file");
        m_pos = pos;
    }

    void skip(size_t count) {
        if (count > remaining()) throw FormatError("Unexpected end of file");
        m_pos += count;
    }

    uint8_t u8() {
        if (remaining() < 1) throw FormatError("Unexpected end of file");
        return m_data[m_pos++];
    }

    bool boolean() { return u8() != 0; }

    uint16_t u16le() { return readLE<uint16_t>(); }
    int16_t i16le() { return readLE<int16_t>(); }
    uint32_t u32le() { return readLE<uint32_t>(); }
    int32_t i32le() { return readLE<int32_t>(); }
    uint64_t u64le() { return readLE<uint64_t>(); }
    int64_t i64le() { return readLE<int64_t>(); }
    uint32_t u32be() { return readBE<uint32_t>(); }

    float f32le() {
        uint32_t raw = u32le();
        float val = 0.f;
        std::memcpy(&val, &raw, sizeof(val));
        return val;
    }

    double f64le() {
        uint64_t raw = u64le();
        double val = 0.0;
        std::memcpy(&val, &raw, sizeof(val));
        return val;
    }

    float f32be() {
        uint32_t raw = readBE<uint32_t>();
        float val = 0.f;
        std::memcpy(&val, &raw, sizeof(val));
        return val;
    }

    double f64be() {
        uint64_t raw = readBE<uint64_t>();
        double val = 0.0;
        std::memcpy(&val, &raw, sizeof(val));
        return val;
    }

    uint64_t readLEBytes(size_t byteCount) {
        if (byteCount == 0 || byteCount > 8) throw FormatError("Invalid byte count");
        uint64_t v = 0;
        for (size_t i = 0; i < byteCount; ++i) {
            v |= static_cast<uint64_t>(u8()) << (i * 8);
        }
        return v;
    }

    uint64_t varU64() {
        uint64_t result = 0;
        for (size_t i = 0; i < 10; ++i) {
            uint8_t byte = u8();
            uint64_t chunk = static_cast<uint64_t>(byte & 0x7Fu);
            if (i == 9 && chunk > 1) throw FormatError("Varint overflow");
            result |= chunk << (i * 7);
            if ((byte & 0x80u) == 0) return result;
        }
        throw FormatError("Varint too large");
    }

    int32_t varI32() {
        uint64_t raw = varU64();
        return static_cast<int32_t>(raw);
    }

    uint32_t leb128u32() {
        uint32_t val = 0;
        uint32_t shift = 0;
        while (shift < 35) {
            uint8_t byte = u8();
            val |= static_cast<uint32_t>(byte & 0x7Fu) << shift;
            if ((byte & 0x80u) == 0) return val;
            shift += 7;
        }
        throw FormatError("LEB128 overflow");
    }

    std::string gdr2String() {
        uint64_t len = varU64();
        if (len > 0xFFFFu || len > remaining()) {
            throw FormatError("Invalid GDR2 string length");
        }
        std::string out(reinterpret_cast<char const*>(m_data.data() + m_pos), static_cast<size_t>(len));
        m_pos += static_cast<size_t>(len);
        return out;
    }

private:
    template <typename T>
    T readLE() {
        if (remaining() < sizeof(T)) throw FormatError("Unexpected end of file");
        std::array<uint8_t, sizeof(T)> bytes{};
        for (size_t i = 0; i < sizeof(T); ++i) bytes[i] = m_data[m_pos + i];
        m_pos += sizeof(T);
        T val{};
        for (size_t i = 0; i < sizeof(T); ++i) {
            if constexpr (std::is_signed_v<T>) {
                using U = std::make_unsigned_t<T>;
                U u = 0;
                for (size_t j = 0; j < sizeof(T); ++j) u |= static_cast<U>(bytes[j]) << (j * 8);
                std::memcpy(&val, &u, sizeof(T));
                return val;
            } else {
                val |= static_cast<T>(bytes[i]) << (i * 8);
            }
        }
        return val;
    }

    template <typename T>
    T readBE() {
        if (remaining() < sizeof(T)) throw FormatError("Unexpected end of file");
        T val{};
        for (size_t i = 0; i < sizeof(T); ++i) {
            val = static_cast<T>((val << 8) | m_data[m_pos + i]);
        }
        m_pos += sizeof(T);
        return val;
    }

    std::vector<uint8_t> const& m_data;
    size_t m_pos = 0;
};

void writeVarU64(std::vector<uint8_t>& out, uint64_t value) {
    if (value == 0) {
        out.push_back(0);
        return;
    }
    while (value > 0) {
        uint8_t byte = static_cast<uint8_t>(value & 0x7Fu);
        value >>= 7;
        if (value > 0) byte |= 0x80u;
        out.push_back(byte);
    }
}

template <typename T>
void writeBE(std::vector<uint8_t>& out, T val) {
    std::array<uint8_t, sizeof(T)> bytes{};
    std::memcpy(bytes.data(), &val, sizeof(T));
    if constexpr (std::endian::native == std::endian::little) {
        std::reverse(bytes.begin(), bytes.end());
    }
    out.insert(out.end(), bytes.begin(), bytes.end());
}

void writeGdr2String(std::vector<uint8_t>& out, std::string const& s) {
    writeVarU64(out, s.size());
    out.insert(out.end(), s.begin(), s.end());
}

// ============================================================================
// Pure-C++ RFC 1951 / 1950 / 1952 DEFLATE / zlib / gzip decompressor
// ============================================================================

struct BitStream {
    uint8_t const* data = nullptr;
    size_t size = 0;
    size_t bytePos = 0;
    uint32_t bitBuf = 0;
    int bitCount = 0;

    bool ensureBits(int n) {
        while (bitCount < n) {
            if (bytePos >= size) return false;
            bitBuf |= static_cast<uint32_t>(data[bytePos++]) << bitCount;
            bitCount += 8;
        }
        return true;
    }

    bool readBits(int n, uint32_t& out) {
        if (n == 0) { out = 0; return true; }
        if (!ensureBits(n)) return false;
        out = bitBuf & ((1u << n) - 1u);
        bitBuf >>= n;
        bitCount -= n;
        return true;
    }

    void alignByte() {
        int drop = bitCount & 7;
        bitBuf >>= drop;
        bitCount -= drop;
    }

    bool readAlignedU16(uint16_t& out) {
        alignByte();
        while (bitCount >= 8) {
            // Unread buffered whole bytes conceptually by checking remaining
            break;
        }
        // Drain bitCount whole bytes from bitBuf or directly from stream
        if (bitCount >= 16) {
            out = static_cast<uint16_t>(bitBuf & 0xFFFFu);
            bitBuf >>= 16;
            bitCount -= 16;
            return true;
        }
        if (bitCount == 8) {
            if (bytePos >= size) return false;
            uint16_t lo = static_cast<uint16_t>(bitBuf & 0xFFu);
            uint16_t hi = data[bytePos++];
            bitBuf = 0;
            bitCount = 0;
            out = static_cast<uint16_t>(lo | (hi << 8));
            return true;
        }
        if (bytePos + 2 > size) return false;
        out = static_cast<uint16_t>(data[bytePos]) | (static_cast<uint16_t>(data[bytePos + 1]) << 8);
        bytePos += 2;
        return true;
    }

    bool readAlignedBytes(size_t count, std::vector<uint8_t>& out) {
        if (out.size() + count > kMaxInflateBytes) return false;
        while (count > 0 && bitCount >= 8) {
            out.push_back(static_cast<uint8_t>(bitBuf & 0xFFu));
            bitBuf >>= 8;
            bitCount -= 8;
            --count;
        }
        if (bytePos + count > size) return false;
        out.insert(out.end(), data + bytePos, data + bytePos + count);
        bytePos += count;
        return true;
    }
};

struct HuffmanTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<uint16_t> symbols;

    bool build(uint8_t const* lengths, size_t numSymbols) {
        count.fill(0);
        for (size_t i = 0; i < numSymbols; ++i) {
            if (lengths[i] > kMaxBits) return false;
            if (lengths[i] > 0) count[lengths[i]]++;
        }
        int total = 0;
        for (int b = 1; b <= kMaxBits; ++b) total += count[b];
        if (total == 0) {
            symbols.clear();
            return true;
        }
        // Check over-subscribed Kraft inequality
        int left = 1;
        for (int b = 1; b <= kMaxBits; ++b) {
            left <<= 1;
            left -= count[b];
            if (left < 0) return false;
        }

        std::array<int, kMaxBits + 1> offs{};
        for (int b = 1; b < kMaxBits; ++b) {
            offs[b + 1] = offs[b] + count[b];
        }
        symbols.assign(static_cast<size_t>(total), 0);
        for (size_t i = 0; i < numSymbols; ++i) {
            if (lengths[i] != 0) {
                symbols[static_cast<size_t>(offs[lengths[i]]++)] = static_cast<uint16_t>(i);
            }
        }
        return true;
    }

    bool decode(BitStream& bs, uint16_t& sym) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t bit = 0;
            if (!bs.readBits(1, bit)) return false;
            code |= static_cast<int>(bit);
            int c = count[len];
            if (code - c < first) {
                sym = symbols[static_cast<size_t>(index + (code - first))];
                return true;
            }
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

bool inflateRawDeflate(uint8_t const* src, size_t len, std::vector<uint8_t>& out, std::string& error) {
    static constexpr uint16_t kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr uint8_t kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr uint16_t kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr uint8_t kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static constexpr uint8_t kCodeLenOrder[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    BitStream bs{src, len};
    out.clear();

    HuffmanTable fixedLit, fixedDist;
    {
        std::array<uint8_t, 288> litLens{};
        for (size_t i = 0; i <= 143; ++i) litLens[i] = 8;
        for (size_t i = 144; i <= 255; ++i) litLens[i] = 9;
        for (size_t i = 256; i <= 279; ++i) litLens[i] = 7;
        for (size_t i = 280; i <= 287; ++i) litLens[i] = 8;
        std::array<uint8_t, 32> distLens{};
        distLens.fill(5);
        fixedLit.build(litLens.data(), litLens.size());
        fixedDist.build(distLens.data(), distLens.size());
    }

    uint32_t bfinal = 0;
    do {
        uint32_t btype = 0;
        if (!bs.readBits(1, bfinal) || !bs.readBits(2, btype)) {
            error = "Truncated DEFLATE block header";
            return false;
        }
        if (btype == 3) {
            error = "Invalid DEFLATE block type";
            return false;
        }
        if (btype == 0) {
            uint16_t blockLen = 0, blockNLen = 0;
            if (!bs.readAlignedU16(blockLen) || !bs.readAlignedU16(blockNLen)) {
                error = "Truncated stored DEFLATE block";
                return false;
            }
            if (static_cast<uint16_t>(blockLen ^ 0xFFFFu) != blockNLen) {
                error = "Corrupt stored DEFLATE length check";
                return false;
            }
            if (!bs.readAlignedBytes(blockLen, out)) {
                error = "Stored DEFLATE block truncated or oversized";
                return false;
            }
            continue;
        }

        HuffmanTable dynLit, dynDist;
        HuffmanTable const* litTable = &fixedLit;
        HuffmanTable const* distTable = &fixedDist;

        if (btype == 2) {
            uint32_t hlitRaw = 0, hdistRaw = 0, hclenRaw = 0;
            if (!bs.readBits(5, hlitRaw) || !bs.readBits(5, hdistRaw) || !bs.readBits(4, hclenRaw)) {
                error = "Truncated dynamic Huffman header";
                return false;
            }
            size_t hlit = hlitRaw + 257;
            size_t hdist = hdistRaw + 1;
            size_t hclen = hclenRaw + 4;
            if (hlit > 286 || hdist > 30) {
                error = "Invalid dynamic Huffman table sizes";
                return false;
            }
            std::array<uint8_t, 19> clLens{};
            for (size_t i = 0; i < hclen; ++i) {
                uint32_t v = 0;
                if (!bs.readBits(3, v)) {
                    error = "Truncated code-length Huffman table";
                    return false;
                }
                clLens[kCodeLenOrder[i]] = static_cast<uint8_t>(v);
            }
            HuffmanTable clTable;
            if (!clTable.build(clLens.data(), clLens.size())) {
                error = "Invalid code-length Huffman tree";
                return false;
            }
            std::vector<uint8_t> allLens(hlit + hdist, 0);
            size_t idx = 0;
            while (idx < allLens.size()) {
                uint16_t sym = 0;
                if (!clTable.decode(bs, sym)) {
                    error = "Truncated dynamic Huffman code lengths";
                    return false;
                }
                if (sym < 16) {
                    allLens[idx++] = static_cast<uint8_t>(sym);
                } else {
                    uint32_t extra = 0;
                    size_t rep = 0;
                    uint8_t val = 0;
                    if (sym == 16) {
                        if (idx == 0 || !bs.readBits(2, extra)) {
                            error = "Invalid dynamic Huffman repeat code";
                            return false;
                        }
                        val = allLens[idx - 1];
                        rep = 3 + extra;
                    } else if (sym == 17) {
                        if (!bs.readBits(3, extra)) {
                            error = "Truncated dynamic Huffman zero repeat";
                            return false;
                        }
                        rep = 3 + extra;
                    } else {
                        if (!bs.readBits(7, extra)) {
                            error = "Truncated dynamic Huffman long zero repeat";
                            return false;
                        }
                        rep = 11 + extra;
                    }
                    if (idx + rep > allLens.size()) {
                        error = "Dynamic Huffman code lengths overflow";
                        return false;
                    }
                    for (size_t k = 0; k < rep; ++k) allLens[idx++] = val;
                }
            }
            if (!dynLit.build(allLens.data(), hlit) || !dynDist.build(allLens.data() + hlit, hdist)) {
                error = "Invalid dynamic literal/distance Huffman tree";
                return false;
            }
            litTable = &dynLit;
            distTable = &dynDist;
        }

        while (true) {
            uint16_t sym = 0;
            if (!litTable->decode(bs, sym)) {
                error = "Truncated DEFLATE symbol";
                return false;
            }
            if (sym < 256) {
                if (out.size() >= kMaxInflateBytes) {
                    error = "Decompressed replay exceeds maximum size limit";
                    return false;
                }
                out.push_back(static_cast<uint8_t>(sym));
            } else if (sym == 256) {
                break;
            } else {
                uint16_t lenIdx = static_cast<uint16_t>(sym - 257);
                if (lenIdx >= 29) {
                    error = "Invalid DEFLATE length code";
                    return false;
                }
                uint32_t extraLen = 0;
                if (!bs.readBits(kLenExtra[lenIdx], extraLen)) {
                    error = "Truncated DEFLATE length extra bits";
                    return false;
                }
                size_t matchLen = kLenBase[lenIdx] + extraLen;

                uint16_t distSym = 0;
                if (!distTable->decode(bs, distSym) || distSym >= 30) {
                    error = "Invalid DEFLATE distance code";
                    return false;
                }
                uint32_t extraDist = 0;
                if (!bs.readBits(kDistExtra[distSym], extraDist)) {
                    error = "Truncated DEFLATE distance extra bits";
                    return false;
                }
                size_t matchDist = kDistBase[distSym] + extraDist;
                if (matchDist == 0 || matchDist > out.size()) {
                    error = "Invalid DEFLATE back-reference distance";
                    return false;
                }
                if (out.size() + matchLen > kMaxInflateBytes) {
                    error = "Decompressed replay exceeds maximum size limit";
                    return false;
                }
                for (size_t i = 0; i < matchLen; ++i) {
                    uint8_t b = out[out.size() - matchDist];
                    out.push_back(b);
                }
            }
        }
    } while (!bfinal);

    return true;
}

// ============================================================================
// Intermediate event + timeline model
// ============================================================================

struct RawEvent {
    int64_t frame = 0;
    uint64_t seq = 0;
    int button = 1;
    bool player2 = false;
    bool down = false;
    bool swift = false;
};

struct ImportTimeline {
    double initFps = 240.0;
    double curFps = 240.0;
    double accTime = 0.0;
    double lastChangeFrame = 0.0;

    explicit ImportTimeline(double fps) {
        initFps = normalizeFps(fps);
        curFps = initFps;
    }

    double timeForFrame(double frame) const {
        return accTime + std::max(0.0, frame - lastChangeFrame) / curFps;
    }

    void changeFps(ParsedMacro& macro, double frame, double nextFps) {
        nextFps = normalizeFps(nextFps);
        accTime = timeForFrame(frame);
        lastChangeFrame = frame;
        curFps = nextFps;
        addWarningOnce(macro, "Dynamic TPS changes were normalized to the initial framerate.");
    }

    int64_t resolveFrame(double sourceFrame) const {
        double t = timeForFrame(sourceFrame);
        return static_cast<int64_t>(std::llround(std::max(0.0, t * initFps)));
    }
};

void pushEvent(
    std::vector<RawEvent>& events,
    int64_t frame,
    int button,
    bool player2,
    bool down,
    bool swift = false
) {
    if (frame < 0) frame = 0;
    RawEvent ev;
    ev.frame = frame;
    ev.seq = events.size();
    ev.button = sanitizeButton(button);
    ev.player2 = player2;
    ev.down = down;
    ev.swift = swift;
    events.push_back(ev);
}

void pushFrameFix(
    ParsedMacro& out,
    int frame,
    bool hasP1,
    float p1x,
    float p1y,
    float p1rot,
    bool p1rotate,
    bool hasP2,
    float p2x,
    float p2y,
    float p2rot,
    bool p2rotate
) {
    if (frame < 0) frame = 0;
    ParsedFrameFix fix;
    fix.frame = frame;
    if (hasP1 && std::isfinite(p1x) && std::isfinite(p1y)) {
        fix.p1x = p1x;
        fix.p1y = p1y;
        fix.p1rot = std::isfinite(p1rot) ? p1rot : 0.f;
        fix.p1rotate = p1rotate;
    }
    if (hasP2 && std::isfinite(p2x) && std::isfinite(p2y)) {
        fix.p2x = p2x;
        fix.p2y = p2y;
        fix.p2rot = std::isfinite(p2rot) ? p2rot : 0.f;
        fix.p2rotate = p2rotate;
    }
    out.frameFixes.push_back(fix);
}

void finishMacro(ParsedMacro& out, std::vector<RawEvent>& events) {
    out.framerate = static_cast<float>(normalizeFps(out.framerate));

    std::sort(events.begin(), events.end(), [](RawEvent const& a, RawEvent const& b) {
        if (a.frame != b.frame) return a.frame < b.frame;
        return a.seq < b.seq;
    });

    std::array<bool, 6> held{};
    out.inputs.clear();
    out.inputs.reserve(events.size());
    for (auto const& ev : events) {
        size_t idx = (ev.player2 ? 3u : 0u) + static_cast<size_t>(ev.button - 1);
        if (!ev.swift && held[idx] == ev.down) {
            continue;
        }
        held[idx] = ev.down;
        out.inputs.push_back(ParsedInput{
            static_cast<uint32_t>(std::clamp<int64_t>(ev.frame, 0, std::numeric_limits<uint32_t>::max())),
            ev.button,
            ev.player2,
            ev.down
        });
    }

    if (!out.frameFixes.empty()) {
        std::map<int, ParsedFrameFix> merged;
        for (auto const& f : out.frameFixes) {
            auto& dst = merged[f.frame];
            dst.frame = f.frame;
            if (f.p1x != 0.f || f.p1y != 0.f || f.p1rot != 0.f) {
                dst.p1x = f.p1x;
                dst.p1y = f.p1y;
                dst.p1rot = f.p1rot;
                dst.p1rotate = f.p1rotate;
            }
            if (f.p2x != 0.f || f.p2y != 0.f || f.p2rot != 0.f) {
                dst.p2x = f.p2x;
                dst.p2y = f.p2y;
                dst.p2rot = f.p2rot;
                dst.p2rotate = f.p2rotate;
            }
        }
        out.frameFixes.clear();
        out.frameFixes.reserve(merged.size());
        for (auto& [k, v] : merged) {
            out.frameFixes.push_back(v);
        }
    }

    if (out.duration <= 0.f && !out.inputs.empty()) {
        out.duration = static_cast<float>(out.inputs.back().frame) / out.framerate;
    }
}

// ============================================================================
// JSON / GDR1 / GDR2 / Echo / MegaHack / TASBot parsers
// ============================================================================

std::optional<json> tryParseJson(std::vector<uint8_t> const& data) {
    if (data.empty()) return std::nullopt;
    size_t i = 0;
    while (i < data.size() && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' || data[i] == '\n')) ++i;
    if (i >= data.size() || (data[i] != '{' && data[i] != '[')) return std::nullopt;
    auto parsed = json::parse(data, nullptr, false);
    if (parsed.is_discarded()) return std::nullopt;
    return parsed;
}

bool xdBotVersionNeedsOffset(std::string ver) {
    if (ver.empty()) return true;
    if (ver.front() == 'v' || ver.front() == 'V') ver.erase(ver.begin());
    auto dash = ver.find_first_of("-+");
    if (dash != std::string::npos) ver = ver.substr(0, dash);
    std::array<int, 3> parts{0, 0, 0};
    size_t idx = 0;
    std::istringstream ss(ver);
    std::string tok;
    while (idx < 3 && std::getline(ss, tok, '.')) {
        auto parsed = parseInt64Strict(tok);
        if (!parsed) return false;
        parts[idx++] = static_cast<int>(*parsed);
    }
    constexpr std::array<int, 3> minVer{2, 3, 6};
    return parts < minVer;
}

void parseDataStringXY(std::string const& s, float& x, float& y) {
    std::istringstream ss(s);
    std::string item;
    for (int i = 0; i < 3; ++i) {
        if (!std::getline(ss, item, ',')) break;
        if (i == 1) x = static_cast<float>(parseDoubleStrict(item).value_or(0.0));
        else if (i == 2) y = static_cast<float>(parseDoubleStrict(item).value_or(0.0));
    }
}

ParsedMacro parseGdrJsonOrMsgpack(json const& root, std::string const& formatName) {
    if (!root.is_object()) throw FormatError("GDR root is not an object");

    ParsedMacro out;
    out.detectedFormat = formatName;

    if (root.contains("gameVersion") && root["gameVersion"].is_number())
        out.gameVersion = root["gameVersion"].get<float>();
    if (root.contains("description") && root["description"].is_string())
        out.description = root["description"].get<std::string>();
    if (root.contains("version") && root["version"].is_number())
        out.version = root["version"].get<float>();
    if (root.contains("duration") && root["duration"].is_number())
        out.duration = root["duration"].get<float>();
    if (root.contains("author") && root["author"].is_string())
        out.author = root["author"].get<std::string>();
    if (root.contains("seed") && root["seed"].is_number())
        out.seed = root["seed"].get<int>();
    if (root.contains("coins") && root["coins"].is_number())
        out.coins = root["coins"].get<int>();
    if (root.contains("ldm") && root["ldm"].is_boolean())
        out.ldm = root["ldm"].get<bool>();
    if (root.contains("framerate") && root["framerate"].is_number())
        out.framerate = static_cast<float>(normalizeFps(root["framerate"].get<double>()));

    if (root.contains("bot") && root["bot"].is_object()) {
        auto const& bot = root["bot"];
        if (bot.contains("name") && bot["name"].is_string())
            out.botName = bot["name"].get<std::string>();
        if (bot.contains("version") && bot["version"].is_string())
            out.botVersion = bot["version"].get<std::string>();
    }
    if (root.contains("level") && root["level"].is_object()) {
        auto const& lvl = root["level"];
        if (lvl.contains("id") && lvl["id"].is_number())
            out.levelId = lvl["id"].get<uint32_t>();
        if (lvl.contains("name") && lvl["name"].is_string())
            out.levelName = lvl["name"].get<std::string>();
    }

    out.xdBotMacro = (out.botName == "xdBot");
    bool rotation = out.botVersion.find("beta.") == std::string::npos &&
                    out.botVersion.find("alpha.") == std::string::npos;
    if (out.xdBotMacro && out.botVersion == "v2.0.0") rotation = true;

    int offset = (out.xdBotMacro && xdBotVersionNeedsOffset(out.botVersion)) ? 1 : 0;

    if (root.contains("inputs") && root["inputs"].is_array()) {
        out.inputs.reserve(root["inputs"].size());
        for (auto const& item : root["inputs"]) {
            if (!item.is_object()) continue;
            if (!item.contains("frame") || !item["frame"].is_number()) continue;
            if (!item.contains("btn") || !item["btn"].is_number()) continue;
            if (!item.contains("2p") || !item["2p"].is_boolean()) continue;
            if (!item.contains("down") || !item["down"].is_boolean()) continue;

            int64_t f = item["frame"].get<int64_t>() + offset;
            if (f < 0) f = 0;
            out.inputs.push_back(ParsedInput{
                static_cast<uint32_t>(f),
                sanitizeButton(item["btn"].get<int>()),
                item["2p"].get<bool>(),
                item["down"].get<bool>()
            });
        }
    }

    if (root.contains("frameFixes") && root["frameFixes"].is_array()) {
        out.frameFixes.reserve(root["frameFixes"].size());
        for (auto const& ff : root["frameFixes"]) {
            if (!ff.is_object() || !ff.contains("frame") || !ff["frame"].is_number()) continue;
            int frame = ff["frame"].get<int>() + offset;
            if (ff.contains("player1") && ff["player1"].is_string()) {
                float p1x = 0.f, p1y = 0.f, p2x = 0.f, p2y = 0.f;
                parseDataStringXY(ff["player1"].get<std::string>(), p1x, p1y);
                bool hasP2 = ff.contains("player2") && ff["player2"].is_string();
                if (hasP2) parseDataStringXY(ff["player2"].get<std::string>(), p2x, p2y);
                pushFrameFix(out, frame, true, p1x, p1y, 0.f, false, hasP2, p2x, p2y, 0.f, false);
            } else if (ff.contains("player1X") && ff["player1X"].is_number() &&
                       ff.contains("player1Y") && ff["player1Y"].is_number()) {
                float p1x = ff["player1X"].get<float>();
                float p1y = ff["player1Y"].get<float>();
                bool hasP2 = ff.contains("player2X") && ff["player2X"].is_number() &&
                             ff.contains("player2Y") && ff["player2Y"].is_number();
                float p2x = hasP2 ? ff["player2X"].get<float>() : 0.f;
                float p2y = hasP2 ? ff["player2Y"].get<float>() : 0.f;
                pushFrameFix(out, frame, true, p1x, p1y, 0.f, false, hasP2, p2x, p2y, 0.f, false);
            } else if (ff.contains("p1") && ff["p1"].is_object()) {
                bool allowRot = out.xdBotMacro ? rotation : false;
                auto const& p1 = ff["p1"];
                float p1x = (p1.contains("x") && p1["x"].is_number()) ? p1["x"].get<float>() : 0.f;
                float p1y = (p1.contains("y") && p1["y"].is_number()) ? p1["y"].get<float>() : 0.f;
                float p1r = (allowRot && p1.contains("r") && p1["r"].is_number()) ? p1["r"].get<float>() : 0.f;
                bool hasP2 = ff.contains("p2") && ff["p2"].is_object();
                float p2x = 0.f, p2y = 0.f, p2r = 0.f;
                if (hasP2) {
                    auto const& p2 = ff["p2"];
                    if (p2.contains("x") && p2["x"].is_number()) p2x = p2["x"].get<float>();
                    if (p2.contains("y") && p2["y"].is_number()) p2y = p2["y"].get<float>();
                    if (allowRot && p2.contains("r") && p2["r"].is_number()) p2r = p2["r"].get<float>();
                }
                pushFrameFix(out, frame, true, p1x, p1y, p1r, allowRot, hasP2, p2x, p2y, p2r, allowRot);
            }
        }
    }

    if (out.duration <= 0.f && !out.inputs.empty()) {
        out.duration = static_cast<float>(out.inputs.back().frame) / out.framerate;
    }
    return out;
}

ParsedMacro parseGDR2(std::vector<uint8_t> const& data) {
    if (!hasMagic(data, "GDR")) throw FormatError("Invalid GDR2 magic");
    ByteReader reader(data);
    reader.skip(3);

    uint64_t version = reader.varU64();
    if (version != 2) throw FormatError("Unsupported GDR2 version");

    std::string inputTag = reader.gdr2String();
    bool hasInputExt = !inputTag.empty();

    ParsedMacro out;
    out.detectedFormat = "GDR2";
    out.version = 2.0f;
    out.author = reader.gdr2String();
    out.description = reader.gdr2String();
    out.duration = reader.f32be();
    uint64_t gv = reader.varU64();
    if (gv >= 1000) out.gameVersion = static_cast<float>(gv) / 10000.f;
    else out.gameVersion = static_cast<float>(gv);
    out.framerate = static_cast<float>(normalizeFps(reader.f64be()));
    out.seed = reader.varI32();
    out.coins = reader.varI32();
    out.ldm = reader.boolean();
    bool platformer = reader.boolean();
    out.botName = reader.gdr2String();
    int32_t botVer = reader.varI32();
    out.botVersion = "v" + std::to_string(botVer);
    out.levelId = static_cast<uint32_t>(reader.varU64());
    out.levelName = reader.gdr2String();
    out.xdBotMacro = (out.botName == "xdBot");

    uint64_t extSize = reader.varU64();
    if (extSize > reader.remaining()) throw FormatError("Invalid GDR2 replay extension size");
    reader.skip(static_cast<size_t>(extSize));
    if (extSize > 0 || hasInputExt) {
        addWarningOnce(out, "GDR2 custom extension data was skipped.");
    }

    uint64_t deathCount = reader.varU64();
    if (deathCount > 10000000 || deathCount > reader.remaining()) throw FormatError("Invalid GDR2 death count");
    for (uint64_t i = 0; i < deathCount; ++i) reader.varU64();

    uint64_t totalInputs = reader.varU64();
    uint64_t p1Inputs = reader.varU64();
    if (p1Inputs > totalInputs || totalInputs > 50000000) {
        throw FormatError("Invalid GDR2 input count");
    }

    std::vector<RawEvent> events;
    events.reserve(static_cast<size_t>(std::min<uint64_t>(totalInputs, 1000000)));

    auto readGroup = [&](uint64_t count, bool player2) {
        uint64_t frame = 0;
        for (uint64_t i = 0; i < count; ++i) {
            uint64_t packed = reader.varU64();
            int button = 1;
            bool down = false;
            if (platformer) {
                frame += (packed >> 3);
                button = sanitizeButton(static_cast<int>((packed >> 1) & 3u));
                down = (packed & 1u) != 0;
            } else {
                frame += (packed >> 1);
                down = (packed & 1u) != 0;
            }
            pushEvent(events, static_cast<int64_t>(frame), button, player2, down);
            if (hasInputExt) {
                uint64_t inExt = reader.varU64();
                if (inExt > reader.remaining()) throw FormatError("Invalid GDR2 input extension size");
                reader.skip(static_cast<size_t>(inExt));
            }
        }
    };
    readGroup(p1Inputs, false);
    readGroup(totalInputs - p1Inputs, true);

    finishMacro(out, events);
    return out;
}

ParsedMacro parseMegaHackJson(json const& root) {
    if (!root.is_object() || !root.contains("meta") || !root["meta"].is_object() ||
        !root.contains("events") || !root["events"].is_array()) {
        throw FormatError("Invalid Mega Hack JSON structure");
    }
    ParsedMacro out;
    out.detectedFormat = "MegaHack JSON";
    out.botName = "MegaHack";
    out.botVersion = "";
    auto const& meta = root["meta"];
    if (meta.contains("fps") && meta["fps"].is_number())
        out.framerate = static_cast<float>(normalizeFps(meta["fps"].get<double>()));
    if (meta.contains("level_name") && meta["level_name"].is_string())
        out.levelName = meta["level_name"].get<std::string>();
    if (meta.contains("level_id") && meta["level_id"].is_number())
        out.levelId = meta["level_id"].get<uint32_t>();

    std::vector<RawEvent> events;
    for (auto const& ev : root["events"]) {
        if (!ev.is_object()) continue;
        if (!ev.contains("frame") || !ev["frame"].is_number()) continue;
        if (!ev.contains("down") || !ev["down"].is_boolean()) continue;
        int64_t frame = ev["frame"].get<int64_t>();
        bool down = ev["down"].get<bool>();
        bool p2 = ev.contains("p2") && ev["p2"].is_boolean() ? ev["p2"].get<bool>() : false;
        int btn = ev.contains("button") && ev["button"].is_number() ? ev["button"].get<int>() : 1;
        pushEvent(events, frame, btn, p2, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseTasBotJson(json const& root) {
    if (!root.is_object()) throw FormatError("Invalid TASBot JSON root");
    if (root.contains("meta") && root.contains("events")) return parseMegaHackJson(root);
    if (!root.contains("macro") || !root["macro"].is_array()) {
        throw FormatError("TASBot JSON missing 'macro' array");
    }

    ParsedMacro out;
    out.detectedFormat = "TASBot JSON";
    out.botName = "TASBot";
    out.botVersion = "";
    if (root.contains("fps") && root["fps"].is_number())
        out.framerate = static_cast<float>(normalizeFps(root["fps"].get<double>()));
    if (root.contains("author") && root["author"].is_string())
        out.author = root["author"].get<std::string>();

    std::vector<RawEvent> events;
    int prevP1 = 0, prevP2 = 0;
    for (auto const& entry : root["macro"]) {
        if (!entry.is_object() || !entry.contains("frame") || !entry["frame"].is_number()) continue;
        int64_t frame = entry["frame"].get<int64_t>();
        int p1Click = 0, p2Click = 0;
        if (entry.contains("player_1") && entry["player_1"].is_object() &&
            entry["player_1"].contains("click") && entry["player_1"]["click"].is_number()) {
            p1Click = entry["player_1"]["click"].get<int>();
        }
        if (entry.contains("player_2") && entry["player_2"].is_object() &&
            entry["player_2"].contains("click") && entry["player_2"]["click"].is_number()) {
            p2Click = entry["player_2"]["click"].get<int>();
        }
        if (p1Click != 0) {
            if (p1Click == 1 && prevP1 == 1) pushEvent(events, frame, 1, false, false);
            pushEvent(events, frame, 1, false, p1Click == 1);
        }
        if (p2Click != 0) {
            if (p2Click == 1 && prevP2 == 1) pushEvent(events, frame, 1, true, false);
            pushEvent(events, frame, 1, true, p2Click == 1);
        }
        prevP1 = p1Click;
        prevP2 = p2Click;
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseEchoJson(json const& root) {
    if (!root.is_object()) throw FormatError("Invalid Echo JSON root");
    ParsedMacro out;
    out.detectedFormat = "Echo JSON";
    out.botName = "Echo";
    out.botVersion = "";

    std::vector<RawEvent> events;
    if (root.contains("Echo Replay") && root["Echo Replay"].is_array()) {
        double fps = (root.contains("FPS") && root["FPS"].is_number()) ? root["FPS"].get<double>() : 240.0;
        out.framerate = static_cast<float>(normalizeFps(fps));
        int64_t startFrame = (root.contains("Starting Frame") && root["Starting Frame"].is_number())
                                 ? root["Starting Frame"].get<int64_t>() : 0;
        for (auto const& e : root["Echo Replay"]) {
            if (!e.is_object()) continue;
            if (!e.contains("Frame") || !e["Frame"].is_number() ||
                !e.contains("Hold") || !e["Hold"].is_boolean()) continue;
            int64_t frame = e["Frame"].get<int64_t>() + startFrame;
            bool down = e["Hold"].get<bool>();
            bool p2 = (e.contains("Player 2") && e["Player 2"].is_boolean()) ? e["Player 2"].get<bool>() : false;
            pushEvent(events, frame, 1, p2, down);
        }
        finishMacro(out, events);
        return out;
    }

    if (!root.contains("inputs") || !root["inputs"].is_array()) {
        throw FormatError("Echo JSON missing inputs array");
    }
    double fps = (root.contains("fps") && root["fps"].is_number()) ? root["fps"].get<double>() : 240.0;
    out.framerate = static_cast<float>(normalizeFps(fps));
    for (auto const& e : root["inputs"]) {
        if (!e.is_object()) continue;
        if (!e.contains("frame") || !e["frame"].is_number() ||
            !e.contains("holding") || !e["holding"].is_boolean()) continue;
        int64_t frame = e["frame"].get<int64_t>();
        bool down = e["holding"].get<bool>();
        bool p2 = (e.contains("player_2") && e["player_2"].is_boolean()) ? e["player_2"].get<bool>() : false;
        pushEvent(events, frame, 1, p2, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseJsonReplay(json const& root, std::string const& filenameLower) {
    if (!root.is_object()) throw FormatError("Replay JSON root must be an object");
    if (root.contains("meta") && root["meta"].is_object() && root.contains("events") && root["events"].is_array()) {
        return parseMegaHackJson(root);
    }
    if (root.contains("Echo Replay") && root["Echo Replay"].is_array()) {
        return parseEchoJson(root);
    }
    if (root.contains("macro") && root["macro"].is_array()) {
        return parseTasBotJson(root);
    }
    if (root.contains("inputs") && root["inputs"].is_array()) {
        if (root.contains("framerate") || !root.contains("fps")) {
            return parseGdrJsonOrMsgpack(root, "GDR JSON");
        }
        auto const& arr = root["inputs"];
        if (!arr.empty() && arr[0].is_object() && arr[0].contains("holding")) {
            return parseEchoJson(root);
        }
        if (!arr.empty() && arr[0].is_object() && arr[0].contains("btn")) {
            return parseGdrJsonOrMsgpack(root, "GDR JSON");
        }
        return parseEchoJson(root);
    }
    if (endsWith(filenameLower, ".mhr.json")) return parseMegaHackJson(root);
    if (endsWith(filenameLower, ".echo.json")) return parseEchoJson(root);
    if (endsWith(filenameLower, ".gdr.json")) return parseGdrJsonOrMsgpack(root, "GDR JSON");
    throw FormatError("Unrecognized replay JSON schema");
}

// ============================================================================
// Binary & Text Format Parsers
// ============================================================================

ParsedMacro parseMegaHackBinary(std::vector<uint8_t> const& data) {
    if (data.size() < 32 || std::memcmp(data.data(), "HACK", 4) != 0) {
        throw FormatError("Invalid Mega Hack binary magic");
    }
    ByteReader reader(data);
    reader.seek(12);

    ParsedMacro out;
    out.detectedFormat = "MegaHack Binary";
    out.botName = "MegaHack";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.u32le())));
    reader.seek(28);
    uint32_t count = reader.u32le();
    if (count > reader.remaining() / 32 + 1) throw FormatError("Invalid Mega Hack action count");

    std::vector<RawEvent> events;
    events.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (reader.remaining() < 32) break;
        reader.skip(2);
        uint8_t downByte = reader.u8();
        uint8_t pByte = reader.u8();
        uint32_t frame = reader.u32le();
        reader.skip(24);
        if (downByte <= 1 && pByte <= 1) {
            pushEvent(events, frame, 1, pByte != 0, downByte == 1);
        }
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseEchoBinary(std::vector<uint8_t> const& data) {
    if (data.size() < 48 || !hasMagic(data, "META")) throw FormatError("Invalid Echo binary header");
    ByteReader reader(data);
    reader.skip(4);
    uint32_t replayType = reader.u32be();
    size_t actionSize = (replayType == 0x44424700u) ? 24u : 6u;

    ParsedMacro out;
    out.detectedFormat = "Echo Binary";
    out.botName = "Echo";
    out.botVersion = "";
    reader.seek(24);
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.f32le())));
    reader.seek(48);

    std::vector<RawEvent> events;
    while (reader.remaining() >= actionSize) {
        size_t start = reader.position();
        uint32_t frame = reader.u32le();
        bool down = reader.u8() == 1;
        bool p2 = reader.u8() != 0;
        reader.seek(start + actionSize);
        pushEvent(events, frame, 1, p2, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseZBotFrame(std::vector<uint8_t> const& data) {
    if (data.size() < 8) throw FormatError("zBot file too small");
    ByteReader reader(data);
    float delta = reader.f32le();
    float speedhack = reader.f32le();
    if (!std::isfinite(delta) || delta <= 0.f) throw FormatError("Invalid zBot delta");
    if (!std::isfinite(speedhack) || speedhack <= 0.f) speedhack = 1.f;

    ParsedMacro out;
    out.detectedFormat = "zBot";
    out.botName = "zBot";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(1.0 / static_cast<double>(delta) / static_cast<double>(speedhack)));

    std::vector<RawEvent> events;
    events.reserve(reader.remaining() / 6);
    while (reader.remaining() >= 6) {
        int32_t frame = reader.i32le();
        bool down = (reader.u8() == '1');
        bool player1 = (reader.u8() == '1');
        pushEvent(events, frame, 1, !player1, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseYBotFrame(std::vector<uint8_t> const& data) {
    if (data.size() < 8) throw FormatError("yBot frame file too small");
    ByteReader reader(data);

    ParsedMacro out;
    out.detectedFormat = "yBot v1";
    out.botName = "yBot";
    out.botVersion = "v1";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.f32le())));
    int32_t count = reader.i32le();
    if (count < 0 || static_cast<size_t>(count) > reader.remaining() / 8 + 1) {
        throw FormatError("Invalid yBot frame action count");
    }

    std::vector<RawEvent> events;
    events.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        uint32_t frame = reader.u32le();
        uint32_t state = reader.u32le();
        bool down = (state & 0b10u) != 0;
        bool player2 = (state & 0b01u) != 0;
        pushEvent(events, frame, 1, player2, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseYBot2(std::vector<uint8_t> const& data) {
    if (data.size() < 16 || !hasMagic(data, "ybot")) throw FormatError("Invalid yBot2 magic");
    ByteReader reader(data);
    reader.skip(4);
    reader.u32le();
    uint32_t metaLength = reader.u32le();
    uint32_t blobs = reader.u32le();
    if (16ull + metaLength > data.size()) throw FormatError("Invalid yBot2 metadata length");

    ParsedMacro out;
    out.detectedFormat = "yBot 2";
    out.botName = "yBot";
    out.botVersion = "v2";
    double initFps = 240.0;
    if (metaLength >= 28) {
        ByteReader metaReader(data, 16 + 24);
        initFps = normalizeFps(static_cast<double>(metaReader.f32le()));
    }
    ImportTimeline timeline(initFps);
    out.framerate = static_cast<float>(timeline.initFps);

    reader.seek(16 + metaLength);
    for (uint32_t i = 0; i < blobs; ++i) {
        uint32_t blobLength = reader.u32le();
        reader.skip(blobLength);
    }

    std::vector<RawEvent> events;
    uint64_t frame = 0;
    while (!reader.eof()) {
        uint64_t value = reader.varU64();
        uint8_t flags = static_cast<uint8_t>(value & 0x0Fu);
        frame += (value >> 4);
        if (flags == 0x0Fu) {
            timeline.changeFps(out, static_cast<double>(frame), static_cast<double>(reader.f32le()));
            continue;
        }
        bool player1 = (flags & 1u) != 0;
        bool down = (flags & 2u) != 0;
        int button = static_cast<int>(flags >> 2);
        if (button < 1 || button > 3) continue;
        pushEvent(events, timeline.resolveFrame(static_cast<double>(frame)), button, !player1, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseTCBot(std::vector<uint8_t> const& data) {
    if (data.size() < 16 + 0x40 || std::memcmp(data.data(), kTCMHeader, 16) != 0) {
        throw FormatError("Invalid TCM header");
    }
    ByteReader reader(data);
    reader.skip(16);

    uint8_t version = reader.u8();
    reader.skip(3);
    float rawFps = reader.f32le();
    reader.skip(0x40 - 8);

    double tps = 240.0;
    if (std::isfinite(rawFps) && rawFps > 0.f) {
        tps = (rawFps < 1.0f) ? (1.0 / static_cast<double>(rawFps)) : static_cast<double>(rawFps);
    }

    ParsedMacro out;
    out.detectedFormat = "TCBot";
    out.botName = "TCBot";
    out.botVersion = "v" + std::to_string(version);
    ImportTimeline timeline(tps);
    out.framerate = static_cast<float>(timeline.initFps);

    std::vector<RawEvent> events;
    if (version == 1) {
        uint32_t count = reader.leb128u32();
        if (count > 5000000) throw FormatError("TCM v1 action count too large");
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t frame = reader.leb128u32();
            uint8_t b = reader.u8();
            uint8_t inputType = b & 0x07u;
            if (inputType >= 3) continue;
            bool down = (b & 0x80u) != 0;
            bool p2 = (b & 0x40u) != 0;
            pushEvent(events, frame, static_cast<int>(inputType) + 1, p2, down);
        }
    } else if (version == 2) {
        uint64_t currentFrame = reader.leb128u32();
        uint64_t lastDelta = 0;

        while (reader.remaining() > 0) {
            uint8_t byte = reader.u8();
            uint8_t deltaData = (byte >> 5) & 0x07u;
            uint8_t inputData = byte & 0x03u;
            bool deltaMagic = (deltaData & 1u) != 0;
            uint8_t deltaBlob = (deltaData >> 1) & 0x03u;

            if (inputData > 0) {
                bool down = (byte & 0x04u) != 0;
                bool p2 = (byte & 0x08u) != 0;
                bool swift = (byte & 0x10u) != 0;
                int button = static_cast<int>(inputData);
                int64_t resolved = timeline.resolveFrame(static_cast<double>(currentFrame));
                pushEvent(events, resolved, button, p2, down, swift);
                if (swift) {
                    pushEvent(events, resolved, button, p2, !down, true);
                }
            } else {
                uint8_t customType = (byte >> 2) & 0x03u;
                bool extra = (byte & 0x10u) != 0;
                if (customType == 3) {
                    if (!extra) {
                        if (reader.remaining() < 4) break;
                        float newRaw = reader.f32le();
                        double nextTps = (std::isfinite(newRaw) && newRaw > 0.f)
                                             ? ((newRaw < 1.0f) ? (1.0 / newRaw) : static_cast<double>(newRaw))
                                             : timeline.curFps;
                        timeline.changeFps(out, static_cast<double>(currentFrame), nextTps);
                    }
                } else {
                    if (extra) {
                        if (reader.remaining() < 8) break;
                        reader.skip(8);
                    }
                    currentFrame = 0;
                }
            }

            uint64_t delta = 0;
            if (deltaBlob == 0) {
                delta = deltaMagic ? lastDelta : 0;
            } else {
                uint64_t rawValue = 0;
                if (deltaBlob == 1) {
                    if (reader.remaining() < 1) break;
                    rawValue = reader.u8();
                } else if (deltaBlob == 2) {
                    if (reader.remaining() < 2) break;
                    rawValue = reader.u16le();
                } else {
                    if (reader.remaining() < 4) break;
                    rawValue = reader.u32le();
                }
                delta = (deltaMagic ? lastDelta : 0) + rawValue;
            }
            if (delta != 0) lastDelta = delta;
            currentFrame += delta;
        }
    } else {
        throw FormatError("Unsupported TCM version " + std::to_string(version));
    }

    finishMacro(out, events);
    return out;
}

void addSilicatePacked(
    std::vector<RawEvent>& events,
    ImportTimeline const& timeline,
    uint32_t packed
) {
    uint32_t frame = packed >> 4;
    bool player2 = (packed & 0b1000u) != 0;
    bool down = (packed & 0b0001u) != 0;
    int button = static_cast<int>((packed & 0b0110u) >> 1);
    pushEvent(events, timeline.resolveFrame(static_cast<double>(frame)), button, player2, down);
}

ParsedMacro parseSilicate2(std::vector<uint8_t> const& data) {
    if (!hasMagic(data, "SILL")) throw FormatError("Invalid Silicate 2 magic");
    ByteReader reader(data);
    reader.skip(4);

    ParsedMacro out;
    out.detectedFormat = "Silicate 2";
    out.botName = "Silicate";
    out.botVersion = "v2";
    ImportTimeline timeline(reader.f64le());
    out.framerate = static_cast<float>(timeline.initFps);

    uint64_t metaSize = reader.u64le();
    if (metaSize > reader.remaining()) throw FormatError("Invalid Silicate 2 meta size");
    reader.skip(static_cast<size_t>(metaSize));

    uint64_t inputCount = reader.u64le();
    uint64_t blobCount = reader.u64le();
    if (blobCount > 1000000) throw FormatError("Invalid Silicate 2 blob count");

    struct BlobInfo { uint64_t byteSize = 0, start = 0, length = 0; };
    std::vector<BlobInfo> blobs;
    blobs.reserve(static_cast<size_t>(blobCount));
    for (uint64_t i = 0; i < blobCount; ++i) {
        BlobInfo b;
        b.byteSize = reader.u64le();
        b.start = reader.u64le();
        b.length = reader.u64le();
        if (b.byteSize == 0 || b.byteSize > 8 || b.start > inputCount || b.length > inputCount) {
            throw FormatError("Invalid Silicate 2 blob");
        }
        blobs.push_back(b);
    }

    std::vector<RawEvent> events;
    events.reserve(static_cast<size_t>(std::min<uint64_t>(inputCount, 1000000)));
    uint64_t currentFrame = 0;
    uint64_t readCount = 0;
    for (auto const& blob : blobs) {
        for (uint64_t i = 0; i < blob.length; ++i) {
            if (readCount >= inputCount) throw FormatError("Invalid Silicate 2 input table");
            uint64_t state = reader.readLEBytes(static_cast<size_t>(blob.byteSize));
            currentFrame += (state >> 5);
            int button = static_cast<int>((state & 0b11100u) >> 2);
            if (button >= 1 && button <= 3) {
                bool down = (state & 1u) != 0;
                bool p2 = (state & 2u) != 0;
                pushEvent(events, timeline.resolveFrame(static_cast<double>(currentFrame)), button, p2, down);
            } else if (button == 7) {
                timeline.changeFps(out, static_cast<double>(currentFrame), reader.f64le());
            }
            ++readCount;
        }
    }
    if (readCount != inputCount) throw FormatError("Invalid Silicate 2 input count");
    if (reader.remaining() < 3 || reader.u8() != 'E' || reader.u8() != 'O' || reader.u8() != 'M') {
        throw FormatError("Invalid Silicate 2 footer");
    }

    finishMacro(out, events);
    return out;
}

struct Slc3Input {
    uint64_t delta = 0;
    int button = 1;
    bool down = false;
    bool player2 = false;
    bool swift = false;
};

Slc3Input readSlc3Input(ByteReader& reader, size_t byteSize) {
    uint64_t state = reader.readLEBytes(byteSize);
    int rawBtn = static_cast<int>((state >> 2) & 0b11u);
    Slc3Input in;
    in.delta = (state >> 4);
    in.swift = (rawBtn == 0);
    in.button = (rawBtn == 0) ? 1 : rawBtn;
    in.down = (state & 1u) != 0;
    in.player2 = (state & 0b10u) != 0;
    return in;
}

void pushSlc3Input(
    std::vector<RawEvent>& events,
    ImportTimeline const& timeline,
    uint64_t& currentFrame,
    Slc3Input const& in,
    uint64_t& actionCount
) {
    currentFrame += in.delta;
    int64_t f = timeline.resolveFrame(static_cast<double>(currentFrame));
    if (in.swift) {
        pushEvent(events, f, 1, in.player2, true, true);
        pushEvent(events, f, 1, in.player2, false, true);
        actionCount += 2;
        return;
    }
    pushEvent(events, f, in.button, in.player2, in.down);
    ++actionCount;
}

ParsedMacro parseSilicate3(std::vector<uint8_t> const& data) {
    if (!hasMagic(data, "SLC3")) throw FormatError("Invalid Silicate 3 magic");
    ByteReader reader(data);

    ParsedMacro out;
    out.detectedFormat = "Silicate 3";
    out.botName = "Silicate";
    out.botVersion = "v3";
    std::vector<RawEvent> events;

    if (data.size() >= 8 && std::memcmp(data.data(), "SLC3RPLY", 8) == 0) {
        reader.skip(8);
        uint16_t metaSize = reader.u16le();
        if (metaSize < 8 || metaSize > reader.remaining()) {
            throw FormatError("Invalid Silicate 3 metadata size");
        }
        ImportTimeline timeline(reader.f64le());
        out.framerate = static_cast<float>(timeline.initFps);
        reader.skip(static_cast<size_t>(metaSize) - 8);

        if (reader.remaining() < 1) throw FormatError("Invalid Silicate 3 footer");
        size_t atomEnd = data.size() - 1;
        uint64_t currentFrame = 0;

        while (reader.position() < atomEnd) {
            if (atomEnd - reader.position() < 12) throw FormatError("Invalid Silicate 3 atom");
            uint32_t atomId = reader.u32le();
            uint64_t atomSize = reader.u64le();
            atomSize &= ~(0xFFull << 56);
            if (atomId == 1) {
                uint64_t actionCount = reader.u64le();
                uint64_t actionsRead = 0;
                while (actionsRead < actionCount && reader.position() < atomEnd) {
                    uint16_t header = reader.u16le();
                    uint16_t sectionType = header >> 14;
                    if (sectionType == 0) {
                        size_t byteSize = static_cast<size_t>(1u << ((header >> 12) & 0b11u));
                        uint64_t length = 1ull << ((header >> 8) & 0b1111u);
                        for (uint64_t i = 0; i < length && actionsRead < actionCount; ++i) {
                            pushSlc3Input(events, timeline, currentFrame, readSlc3Input(reader, byteSize), actionsRead);
                        }
                    } else if (sectionType == 1) {
                        size_t byteSize = static_cast<size_t>(1u << ((header >> 12) & 0b11u));
                        uint64_t length = 1ull << ((header >> 8) & 0b1111u);
                        uint64_t repeats = 1ull << ((header >> 3) & 0b11111u);
                        std::vector<Slc3Input> seq;
                        seq.reserve(static_cast<size_t>(std::min<uint64_t>(length, 65536)));
                        for (uint64_t i = 0; i < length; ++i) {
                            seq.push_back(readSlc3Input(reader, byteSize));
                        }
                        for (uint64_t r = 0; r < repeats && actionsRead < actionCount; ++r) {
                            for (auto const& in : seq) {
                                if (actionsRead >= actionCount) break;
                                pushSlc3Input(events, timeline, currentFrame, in, actionsRead);
                            }
                        }
                    } else if (sectionType == 2) {
                        size_t byteSize = static_cast<size_t>(1u << ((header >> 8) & 0b11u));
                        uint16_t specialType = (header >> 10) & 0b1111u;
                        currentFrame += reader.readLEBytes(byteSize);
                        if (specialType == 3) {
                            timeline.changeFps(out, static_cast<double>(currentFrame), reader.f64le());
                        } else if (specialType <= 2) {
                            reader.u64le();
                        } else if (specialType != 4) {
                            throw FormatError("Invalid Silicate 3 special section");
                        }
                        ++actionsRead;
                    } else {
                        throw FormatError("Invalid Silicate 3 section");
                    }
                }
                if (actionsRead != actionCount) throw FormatError("Invalid Silicate 3 action count");
            } else {
                if (atomSize > static_cast<uint64_t>(atomEnd - reader.position())) {
                    throw FormatError("Invalid Silicate 3 atom size");
                }
                reader.skip(static_cast<size_t>(atomSize));
            }
        }
        if (reader.u8() != 0xCC) throw FormatError("Invalid Silicate 3 footer");
        finishMacro(out, events);
        return out;
    }

    reader.skip(4);
    ImportTimeline timeline(reader.f64le());
    out.framerate = static_cast<float>(timeline.initFps);
    uint32_t atomCount = reader.u32le();
    for (uint32_t a = 0; a < atomCount && reader.remaining() > 0; ++a) {
        uint8_t atomType = reader.u8();
        uint32_t atomSize = reader.u32le();
        size_t start = reader.position();
        if (atomSize > reader.remaining()) throw FormatError("Invalid Silicate 3 atom size");
        if (atomType == 1) {
            uint32_t count = reader.u32le();
            for (uint32_t i = 0; i < count && reader.position() + 4 <= start + atomSize; ++i) {
                addSilicatePacked(events, timeline, reader.u32le());
            }
        }
        reader.seek(start + atomSize);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseSilicate1(std::vector<uint8_t> const& data) {
    if (hasMagic(data, "SILL")) return parseSilicate2(data);
    if (hasMagic(data, "SLC3")) return parseSilicate3(data);
    if (data.size() < 12) throw FormatError("Silicate 1 file too small");

    ByteReader reader(data);
    ParsedMacro out;
    out.detectedFormat = "Silicate 1";
    out.botName = "Silicate";
    out.botVersion = "v1";
    ImportTimeline timeline(reader.f64le());
    out.framerate = static_cast<float>(timeline.initFps);
    uint32_t count = reader.u32le();
    if (count > reader.remaining() / 4 + 1) throw FormatError("Invalid Silicate action count");

    std::vector<RawEvent> events;
    events.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        addSilicatePacked(events, timeline, reader.u32le());
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseReplayEngine2(std::vector<uint8_t> const& data) {
    if (data.size() >= 12 && hasMagic(data, "RE21")) {
        ByteReader reader(data);
        reader.skip(4);
        uint32_t p1Count = reader.u32le();
        uint32_t p2Count = reader.u32le();
        uint64_t total = static_cast<uint64_t>(p1Count) + p2Count;
        if (total > reader.remaining() / 16 + 1) throw FormatError("Invalid ReplayEngine 2.1 action count");

        ParsedMacro out;
        out.detectedFormat = "ReplayEngine 2.1";
        out.botName = "ReplayEngine";
        out.botVersion = "v2.1";
        out.framerate = 240.f;

        std::vector<RawEvent> events;
        events.reserve(static_cast<size_t>(total));
        auto readBlock = [&](uint32_t count, bool p2) {
            for (uint32_t i = 0; i < count; ++i) {
                size_t start = reader.position();
                uint32_t frame = reader.u32le();
                bool down = reader.u8() != 0;
                reader.seek(start + 8);
                int32_t btn = reader.i32le();
                reader.seek(start + 16);
                pushEvent(events, frame, btn, p2, down);
            }
        };
        readBlock(p1Count, false);
        readBlock(p2Count, true);
        finishMacro(out, events);
        return out;
    }

    if (data.size() < 7 || !hasMagic(data, "RE2")) throw FormatError("Invalid ReplayEngine 2 magic");
    ByteReader reader(data);
    reader.skip(3);

    ParsedMacro out;
    out.detectedFormat = "ReplayEngine 2";
    out.botName = "ReplayEngine";
    out.botVersion = "v2";
    out.framerate = 240.f;

    uint32_t count = reader.u32le();
    if (count > reader.remaining() / 16 + 1) throw FormatError("Invalid ReplayEngine 2 action count");

    std::vector<RawEvent> events;
    events.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        size_t start = reader.position();
        uint32_t frame = reader.u32le();
        bool down = reader.u8() != 0;
        reader.seek(start + 8);
        int32_t btn = reader.i32le();
        bool p2 = reader.u8() != 0;
        reader.seek(start + 16);
        pushEvent(events, frame, btn, p2, down);
    }
    finishMacro(out, events);
    return out;
}

void readReplayEngineFrame(ByteReader& reader, ParsedMacro& out) {
    size_t start = reader.position();
    uint32_t frame = reader.u32le();
    float x = reader.f32le();
    float y = reader.f32le();
    float rot = reader.f32le();
    reader.f64le(); // yVel
    bool pFlag = reader.u8() != 0;
    reader.seek(start + 32);
    // In RE1 frame records b24 == 1 denotes player 1; b24 == 0 denotes player 2
    bool p1 = pFlag;
    pushFrameFix(
        out, static_cast<int>(frame),
        p1, x, y, rot, true,
        !p1, x, y, rot, true
    );
}

ParsedMacro parseReplayEngine3(std::vector<uint8_t> const& data) {
    if (data.size() < 20) throw FormatError("ReplayEngine 3 file too small");
    ByteReader reader(data);

    ParsedMacro out;
    out.detectedFormat = "ReplayEngine 3";
    out.botName = "ReplayEngine";
    out.botVersion = "v3";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.f32le())));

    uint32_t p1Frames = reader.u32le();
    uint32_t p2Frames = reader.u32le();
    uint32_t ac1 = reader.u32le();
    uint32_t ac2 = reader.u32le();

    size_t frameBytes = (static_cast<size_t>(p1Frames) + p2Frames) * 32;
    if (frameBytes > reader.remaining()) throw FormatError("Invalid ReplayEngine 3 frame data");
    for (uint32_t i = 0; i < p1Frames + p2Frames; ++i) {
        readReplayEngineFrame(reader, out);
    }

    size_t actionBytes = (static_cast<size_t>(ac1) + ac2) * 16;
    if (actionBytes > reader.remaining()) throw FormatError("Invalid ReplayEngine 3 action data");

    std::vector<RawEvent> events;
    events.reserve(static_cast<size_t>(ac1) + ac2);

    bool p1OnlyInSecondBlock = (ac1 == 0 && ac2 > 0 && p2Frames == 0);
    auto readActions = [&](uint32_t count, bool defaultP2) {
        for (uint32_t i = 0; i < count; ++i) {
            size_t start = reader.position();
            uint32_t frame = reader.u32le();
            bool down = reader.u8() != 0;
            reader.seek(start + 8);
            int32_t btn = reader.i32le();
            uint8_t pFlag = reader.u8();
            reader.seek(start + 16);
            bool p2 = p1OnlyInSecondBlock ? (pFlag != 0) : defaultP2;
            pushEvent(events, frame, btn, p2, down);
        }
    };
    readActions(ac1, false);
    readActions(ac2, true);

    finishMacro(out, events);
    return out;
}

ParsedMacro parseReplayEngine1(std::vector<uint8_t> const& data) {
    if (data.size() < 12) throw FormatError("ReplayEngine 1 file too small");
    ByteReader reader(data);

    ParsedMacro out;
    out.detectedFormat = "ReplayEngine 1";
    out.botName = "ReplayEngine";
    out.botVersion = "v1";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.f32le())));

    uint32_t frameCount = reader.u32le();
    uint32_t actionCount = reader.u32le();
    size_t frameBytes = static_cast<size_t>(frameCount) * 32;
    if (frameBytes > reader.remaining()) throw FormatError("Invalid ReplayEngine frame data");
    for (uint32_t i = 0; i < frameCount; ++i) {
        readReplayEngineFrame(reader, out);
    }

    std::vector<RawEvent> events;
    if (actionCount > 0) {
        size_t actionSize = reader.remaining() / actionCount;
        if (actionSize != 8 && actionSize != 16) throw FormatError("Unknown ReplayEngine action layout");
        events.reserve(actionCount);
        for (uint32_t i = 0; i < actionCount; ++i) {
            size_t start = reader.position();
            uint32_t frame = reader.u32le();
            bool down = reader.u8() != 0;
            int32_t btn = 1;
            bool p2 = false;
            if (actionSize == 16) {
                reader.seek(start + 8);
                btn = reader.i32le();
                p2 = reader.u8() != 0;
            } else {
                p2 = reader.u8() != 0;
            }
            reader.seek(start + actionSize);
            pushEvent(events, frame, btn, p2, down);
        }
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseZephyrus(std::vector<uint8_t> const& data) {
    if (data.size() < 15) throw FormatError("Zephyrus file too small");
    ByteReader reader(data);
    if (reader.u16le() != 0x525Au) throw FormatError("Invalid Zephyrus magic");
    uint8_t version = reader.u8();
    if (version != 2) throw FormatError("Unsupported Zephyrus version");

    ParsedMacro out;
    out.detectedFormat = "Zephyrus";
    out.botName = "Zephyrus";
    out.botVersion = "v2";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.u32le())));
    uint32_t actionCount = reader.u32le();
    uint32_t frameFixCount = reader.u32le();
    if (actionCount > reader.remaining() / 5 + 1) throw FormatError("Invalid Zephyrus action count");

    std::vector<RawEvent> events;
    events.reserve(actionCount);
    for (uint32_t i = 0; i < actionCount; ++i) {
        uint32_t frame = reader.u32le();
        uint8_t flags = reader.u8();
        bool p2 = (flags & 0b10000000u) != 0;
        bool down = (flags & 0b01000000u) != 0;
        int btn = static_cast<int>((flags & 0b00110000u) >> 4);
        pushEvent(events, frame, btn, p2, down);
    }

    for (uint32_t i = 0; i < frameFixCount; ++i) {
        if (reader.remaining() < 25) throw FormatError("Invalid Zephyrus frame-fix data");
        uint32_t frame = reader.u32le();
        float x1 = reader.f32le();
        float y1 = reader.f32le();
        reader.f64le();
        float r1 = reader.f32le();
        bool hasP2 = reader.u8() != 0;
        float x2 = 0.f, y2 = 0.f, r2 = 0.f;
        if (hasP2) {
            if (reader.remaining() < 20) throw FormatError("Invalid Zephyrus P2 frame-fix data");
            x2 = reader.f32le();
            y2 = reader.f32le();
            reader.f64le();
            r2 = reader.f32le();
        }
        pushFrameFix(out, static_cast<int>(frame), true, x1, y1, r1, true, hasP2, x2, y2, r2, true);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseDDHOR(std::vector<uint8_t> const& data) {
    if (data.size() < 14 || !hasMagic(data, "DDHR")) throw FormatError("Invalid DDHOR magic");
    ByteReader reader(data);
    reader.skip(4);

    ParsedMacro out;
    out.detectedFormat = "DDHOR";
    out.botName = "DDHOR";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.i16le())));
    int32_t p1Count = reader.i32le();
    int32_t p2Count = reader.i32le();
    int32_t total = std::max(0, p1Count) + std::max(0, p2Count);
    if (total > static_cast<int32_t>(reader.remaining() / 5 + 1)) throw FormatError("Invalid DDHOR action count");

    std::vector<RawEvent> events;
    events.reserve(static_cast<size_t>(total));
    for (int32_t i = 0; i < total; ++i) {
        float frame = reader.f32le();
        bool down = (reader.u8() == 0);
        bool p2 = (i >= p1Count);
        pushEvent(events, static_cast<int64_t>(std::llround(frame)), 1, p2, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseReplayBot(std::vector<uint8_t> const& data) {
    if (data.size() < 10 || !hasMagic(data, "RPLY")) throw FormatError("Invalid ReplayBot magic");
    ByteReader reader(data);
    reader.skip(4);
    uint8_t version = reader.u8();
    if (version != 2) throw FormatError("Only ReplayBot v2 replays are supported");
    if (reader.u8() != 1) throw FormatError("ReplayBot replay is not frame-based");

    ParsedMacro out;
    out.detectedFormat = "ReplayBot";
    out.botName = "ReplayBot";
    out.botVersion = "v2";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.f32le())));

    std::vector<RawEvent> events;
    while (reader.remaining() >= 5) {
        uint32_t frame = reader.u32le();
        uint8_t state = reader.u8();
        pushEvent(events, frame, 1, (state >> 1) != 0, (state & 1u) != 0);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseRush(std::vector<uint8_t> const& data) {
    if (data.size() < 2) throw FormatError("Rush file too small");
    ByteReader reader(data);

    ParsedMacro out;
    out.detectedFormat = "Rush";
    out.botName = "Rush";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.i16le())));

    std::vector<RawEvent> events;
    while (reader.remaining() >= 5) {
        int32_t frame = reader.i32le();
        uint8_t state = reader.u8();
        pushEvent(events, frame, 1, (state >> 1) != 0, (state & 1u) != 0);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseKDBot(std::vector<uint8_t> const& data) {
    if (data.size() < 4) throw FormatError("KDBot file too small");
    ByteReader reader(data);

    ParsedMacro out;
    out.detectedFormat = "KDBot";
    out.botName = "KDBot";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.f32le())));

    std::vector<RawEvent> events;
    while (reader.remaining() >= 6) {
        int32_t frame = reader.i32le();
        bool down = (reader.u8() == 1);
        bool p2 = (reader.u8() == 1);
        pushEvent(events, frame, 1, p2, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseRBot(std::vector<uint8_t> const& data) {
    std::vector<uint8_t> uncompressed;
    std::vector<uint8_t> const* source = &data;
    if (data.size() >= 2 && data[0] == 0x1Fu && data[1] == 0x8Bu) {
        std::string err;
        if (!inflateDeflateStream(data, uncompressed, err)) {
            throw FormatError("Failed to decompress RBot gzip replay: " + err);
        }
        source = &uncompressed;
    }
    if (source->size() < 8) throw FormatError("RBot replay too small");

    ByteReader reader(*source);
    ParsedMacro out;
    out.detectedFormat = "RBot";
    out.botName = "RBot";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.u32le())));
    uint32_t count = reader.u32le();
    if (count > reader.remaining() / 6 + 1) throw FormatError("Invalid RBot action count");

    std::vector<RawEvent> events;
    events.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t frame = reader.u32le();
        bool down = reader.u8() != 0;
        bool p1 = reader.u8() != 0;
        pushEvent(events, frame, 1, !p1, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseGDMO(std::vector<uint8_t> const& data) {
    if (data.size() < 8) throw FormatError("GDMO file too small");
    {
        ByteReader r(data);
        uint32_t count = r.u32le();
        if (count > 0 && count <= 5000000 && 4ull + static_cast<uint64_t>(count) * 16 <= data.size()) {
            bool validTimes = true;
            std::vector<RawEvent> events;
            events.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                double t = r.f64le();
                int32_t btn = r.i32le();
                bool down = r.u8() != 0;
                bool p1 = r.u8() != 0;
                r.skip(2);
                if (!std::isfinite(t) || t < -1.0 || t > 86400.0 * 30.0) {
                    validTimes = false;
                    break;
                }
                pushEvent(events, static_cast<int64_t>(std::llround(std::max(0.0, t) * 240.0)), btn, !p1, down);
            }
            if (validTimes) {
                ParsedMacro out;
                out.detectedFormat = "GDMO";
                out.botName = "GDMO";
                out.botVersion = "";
                out.framerate = 240.f;
                if (r.remaining() >= 4) {
                    uint32_t corrCount = r.u32le();
                    size_t corrSize = corrCount == 0 ? 0 : r.remaining() / corrCount;
                    if (corrCount > 0 && (corrSize == 56 || corrSize == 0x23a8)) {
                        for (uint32_t i = 0; i < corrCount; ++i) {
                            size_t start = r.position();
                            double t = r.f64le();
                            bool p1 = r.u8() != 0;
                            r.seek(start + 16);
                            r.f64le();
                            r.f64le();
                            float x = r.f32le();
                            float y = r.f32le();
                            r.skip(8);
                            float rot = r.f32le();
                            r.seek(start + corrSize);
                            int f = static_cast<int>(std::llround(std::max(0.0, t) * 240.0));
                            pushFrameFix(out, f, p1, x, y, rot, true, !p1, x, y, rot, true);
                        }
                    }
                }
                finishMacro(out, events);
                return out;
            }
        }
    }

    if (data.size() < 12) throw FormatError("GDMO legacy file too small");
    ByteReader reader(data);
    ParsedMacro out;
    out.detectedFormat = "GDMO";
    out.botName = "GDMO";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(static_cast<double>(reader.f32le())));
    uint32_t count = reader.u32le();
    reader.u32le();
    if (count > reader.remaining() / 24 + 1) throw FormatError("Invalid GDMO action count");

    std::vector<RawEvent> events;
    events.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        size_t start = reader.position();
        bool down = reader.u8() != 0;
        bool p2 = reader.u8() != 0;
        reader.seek(start + 4);
        uint32_t frame = reader.u32le();
        reader.f64le();
        float x = reader.f32le();
        float y = reader.f32le();
        reader.seek(start + 24);
        pushEvent(events, frame, 1, p2, down);
        pushFrameFix(out, static_cast<int>(frame), !p2, x, y, 0.f, false, p2, x, y, 0.f, false);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseUvBot(std::vector<uint8_t> const& data) {
    if (data.size() < 18 || !hasMagic(data, "UVBOT")) throw FormatError("Invalid uvBot magic");
    ByteReader reader(data);
    reader.skip(5);
    uint8_t version = reader.u8();
    if (version != 1 && version != 2) throw FormatError("Unsupported uvBot version");

    ParsedMacro out;
    out.detectedFormat = "uvBot";
    out.botName = "uvBot";
    out.botVersion = "v" + std::to_string(version);
    out.framerate = static_cast<float>(version == 2 ? normalizeFps(static_cast<double>(reader.f32le())) : 240.0);

    int32_t inputCount = reader.i32le();
    int32_t p1Phys = reader.i32le();
    int32_t p2Phys = reader.i32le();
    if (inputCount < 0 || inputCount > static_cast<int32_t>(reader.remaining() / 9 + 1)) {
        throw FormatError("Invalid uvBot input count");
    }

    std::vector<RawEvent> events;
    events.reserve(static_cast<size_t>(inputCount));
    for (int32_t i = 0; i < inputCount; ++i) {
        uint64_t frame = reader.u64le();
        uint8_t flags = reader.u8();
        bool down = (flags & 1u) != 0;
        uint8_t packed = flags >> 1;
        int button = static_cast<int>((packed % 3u) + 1u);
        bool p2 = packed > 2;
        pushEvent(events, static_cast<int64_t>(frame), button, p2, down);
    }

    int32_t totalPhys = std::max(0, p1Phys) + std::max(0, p2Phys);
    if (static_cast<size_t>(totalPhys) * 28 > reader.remaining()) {
        throw FormatError("Invalid uvBot physics data");
    }
    for (int32_t i = 0; i < std::max(0, p1Phys); ++i) {
        uint64_t frame = reader.u64le();
        float x = reader.f32le();
        float y = reader.f32le();
        float rot = reader.f32le();
        reader.f64le();
        pushFrameFix(out, static_cast<int>(frame), true, x, y, rot, true, false, 0.f, 0.f, 0.f, false);
    }
    for (int32_t i = 0; i < std::max(0, p2Phys); ++i) {
        uint64_t frame = reader.u64le();
        float x = reader.f32le();
        float y = reader.f32le();
        float rot = reader.f32le();
        reader.f64le();
        pushFrameFix(out, static_cast<int>(frame), false, 0.f, 0.f, 0.f, false, true, x, y, rot, true);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseXdBot(std::vector<uint8_t> const& data) {
    std::string text(reinterpret_cast<char const*>(data.data()), data.size());
    auto lines = splitLines(text);

    ParsedMacro out;
    out.detectedFormat = "xdBot v1";
    out.botName = "xdBot";
    out.botVersion = "v1";
    out.framerate = 240.f;

    std::vector<RawEvent> events;
    for (auto const& line : lines) {
        if (line.empty()) continue;
        std::vector<std::string> parts;
        std::istringstream ss(line);
        std::string item;
        while (std::getline(ss, item, '|')) parts.push_back(item);

        if (parts.size() < 4) {
            if (toLowerCopy(parts[0]) == "android") {
                out.framerate = 60.f;
            } else if (auto fps = parseDoubleStrict(parts[0])) {
                out.framerate = static_cast<float>(normalizeFps(*fps));
            }
            continue;
        }

        auto frameOpt = parseInt64Strict(parts[0]);
        if (!frameOpt) continue;
        bool down = (parts[1] == "1");
        int btn = sanitizeButton(static_cast<int>(parseInt64Strict(parts[2]).value_or(1)));
        bool p2 = (parts[3] != "1");
        bool posOnly = (parts.size() > 4 && parts[4] == "1");

        if (!posOnly) {
            pushEvent(events, *frameOpt, btn, p2, down);
        }

        if (parts.size() >= 14 && (posOnly || parts[5] != "-80085")) {
            float p1x = static_cast<float>(parseDoubleStrict(parts[5]).value_or(0.0));
            float p1y = static_cast<float>(parseDoubleStrict(parts[6]).value_or(0.0));
            float p1r = static_cast<float>(parseDoubleStrict(parts[7]).value_or(0.0));
            float p2x = static_cast<float>(parseDoubleStrict(parts[11]).value_or(0.0));
            float p2y = static_cast<float>(parseDoubleStrict(parts[12]).value_or(0.0));
            float p2r = static_cast<float>(parseDoubleStrict(parts[13]).value_or(0.0));
            bool hasP1 = (p1x != -80085.f && p1y != -80085.f && (p1x != 0.f || p1y != 0.f));
            bool hasP2 = (p2x != -80085.f && p2y != -80085.f && (p2x != 0.f || p2y != 0.f));
            if (hasP1 || hasP2) {
                pushFrameFix(out, static_cast<int>(*frameOpt), hasP1, p1x, p1y, p1r, false, hasP2, p2x, p2y, p2r, false);
            }
        }
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseXBotFrame(std::vector<uint8_t> const& data) {
    std::string text(reinterpret_cast<char const*>(data.data()), data.size());
    auto lines = splitLines(text);
    if (lines.size() < 2 || toLowerCopy(lines[1]) != "frames") {
        throw FormatError("xBot file is not in frame format");
    }
    auto fps = parseDoubleStrict(lines[0]);
    if (!fps) throw FormatError("Invalid xBot framerate header");

    ParsedMacro out;
    out.detectedFormat = "xBot";
    out.botName = "xBot";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(*fps));

    std::vector<RawEvent> events;
    for (size_t i = 2; i < lines.size(); ++i) {
        if (lines[i].empty()) continue;
        std::istringstream ss(lines[i]);
        int state = 0;
        int64_t frame = 0;
        ss >> state >> frame;
        if (!ss) continue;
        bool p2 = state > 1;
        bool down = (state % 2) == 1;
        pushEvent(events, frame, 1, p2, down);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parsePlaintext(std::vector<uint8_t> const& data) {
    std::string text(reinterpret_cast<char const*>(data.data()), data.size());
    auto lines = splitLines(text);
    if (lines.empty()) throw FormatError("Empty plaintext macro");

    auto fps = parseDoubleStrict(lines[0]);
    if (!fps) throw FormatError("Invalid plaintext FPS header");

    ParsedMacro out;
    out.detectedFormat = "Plaintext";
    out.botName = "Plaintext";
    out.botVersion = "";
    out.framerate = static_cast<float>(normalizeFps(*fps));

    std::vector<RawEvent> events;
    for (size_t i = 1; i < lines.size(); ++i) {
        if (lines[i].empty()) continue;
        std::istringstream ss(lines[i]);
        double frame = 0.0;
        int down = 0;
        int button = 1;
        int p1Flag = 1;
        ss >> frame >> down >> button >> p1Flag;
        if (!ss) continue;
        bool p2 = (p1Flag == 0);
        pushEvent(events, static_cast<int64_t>(std::llround(frame)), button, p2, down == 1);
    }
    finishMacro(out, events);
    return out;
}

ParsedMacro parseAmethyst(std::vector<uint8_t> const& data) {
    std::string text(reinterpret_cast<char const*>(data.data()), data.size());
    auto lines = splitLines(text);

    ParsedMacro out;
    out.detectedFormat = "Amethyst";
    out.botName = "Amethyst";
    out.botVersion = "";
    out.framerate = 240.f;

    std::vector<RawEvent> events;
    size_t cursor = 0;
    auto readGroup = [&](bool p2, bool down) {
        if (cursor >= lines.size()) throw FormatError("Unexpected end of Amethyst replay");
        auto countOpt = parseInt64Strict(lines[cursor++]);
        if (!countOpt || *countOpt < 0 || *countOpt > 5000000) {
            throw FormatError("Invalid Amethyst input count");
        }
        for (int64_t i = 0; i < *countOpt; ++i) {
            if (cursor >= lines.size()) throw FormatError("Unexpected end of Amethyst replay");
            auto tOpt = parseDoubleStrict(lines[cursor++]);
            if (!tOpt) throw FormatError("Invalid Amethyst timestamp");
            int64_t frame = static_cast<int64_t>(std::llround(std::max(0.0, *tOpt) * 240.0));
            pushEvent(events, frame, 1, p2, down);
        }
    };
    readGroup(false, true);
    readGroup(false, false);
    readGroup(true, true);
    readGroup(true, false);

    finishMacro(out, events);
    return out;
}

ParsedMacro parseCML(std::vector<uint8_t> const& data) {
    std::vector<uint8_t> inflated;
    std::vector<uint8_t> const* payload = &data;
    std::string inflateErr;
    if (data.size() >= 2 && ((data[0] == 0x1Fu && data[1] == 0x8Bu) ||
        ((data[0] & 0x0Fu) == 8 && ((data[0] * 256u + data[1]) % 31u == 0)))) {
        if (inflateDeflateStream(data, inflated, inflateErr)) {
            payload = &inflated;
        }
    }
    if (hasMagic(*payload, "GDR") && payload->size() >= 4 && (*payload)[3] == 2) {
        return parseGDR2(*payload);
    }
    if (auto j = tryParseJson(*payload)) {
        return parseJsonReplay(*j, ".cml");
    }
    auto msg = json::from_msgpack(*payload, true, false);
    if (!msg.is_discarded() && msg.is_object() && msg.contains("inputs")) {
        return parseGdrJsonOrMsgpack(msg, "GDR (Camellia)");
    }
    throw FormatError("Unsupported or proprietary .cml replay format; export as .gdr, .gdr2, or .gdr.json");
}

} // namespace

// ============================================================================
// Public API
// ============================================================================

std::vector<std::string> const& supportedExtensions() {
    static const std::vector<std::string> exts = {
        ".gdr", ".gdr2", ".json", ".xd", ".tcm",
        ".slc", ".slc2", ".slc3", ".ybot", ".ybf",
        ".re", ".re2", ".re21", ".re3", ".mhr",
        ".zbf", ".echo", ".zr", ".ddhor", ".xbot",
        ".rbot", ".kd", ".replaybot", ".rsh", ".uv",
        ".thyst", ".macro", ".txt", ".cml"
    };
    return exts;
}

bool isSupportedMacroFile(std::filesystem::path const& path) {
    std::string ext = toLowerCopy(path.extension().string());
    if (ext.empty()) return false;
    auto const& list = supportedExtensions();
    return std::find(list.begin(), list.end(), ext) != list.end();
}

std::string cleanMacroStem(std::filesystem::path const& path) {
    std::string name = path.filename().string();
    std::string lower = toLowerCopy(name);
    for (std::string_view compound : { ".gdr.json", ".mhr.json", ".echo.json" }) {
        if (endsWith(lower, compound)) {
            return name.substr(0, name.size() - compound.size());
        }
    }
    return path.stem().string();
}

bool inflateDeflateStream(
    std::vector<uint8_t> const& compressed,
    std::vector<uint8_t>& out,
    std::string& error
) {
    if (compressed.empty()) {
        error = "Empty compressed stream";
        return false;
    }

    // RFC 1952 gzip
    if (compressed.size() >= 18 && compressed[0] == 0x1Fu && compressed[1] == 0x8Bu && compressed[2] == 0x08u) {
        uint8_t flg = compressed[3];
        size_t pos = 10;
        if (flg & 0x04u) { // FEXTRA
            if (pos + 2 > compressed.size()) { error = "Truncated gzip extra header"; return false; }
            uint16_t xlen = static_cast<uint16_t>(compressed[pos]) | (static_cast<uint16_t>(compressed[pos + 1]) << 8);
            pos += 2 + xlen;
        }
        if (flg & 0x08u) { // FNAME
            while (pos < compressed.size() && compressed[pos] != 0) ++pos;
            ++pos;
        }
        if (flg & 0x10u) { // FCOMMENT
            while (pos < compressed.size() && compressed[pos] != 0) ++pos;
            ++pos;
        }
        if (flg & 0x02u) { // FHCRC
            pos += 2;
        }
        if (pos + 8 > compressed.size()) {
            error = "Truncated gzip header";
            return false;
        }
        return inflateRawDeflate(compressed.data() + pos, compressed.size() - pos - 8, out, error);
    }

    // RFC 1950 zlib
    if (compressed.size() >= 6 && (compressed[0] & 0x0Fu) == 8 &&
        ((static_cast<uint16_t>(compressed[0]) * 256u + compressed[1]) % 31u == 0)) {
        size_t pos = 2;
        if (compressed[1] & 0x20u) pos += 4;
        if (pos + 4 > compressed.size()) {
            error = "Truncated zlib header";
            return false;
        }
        return inflateRawDeflate(compressed.data() + pos, compressed.size() - pos - 4, out, error);
    }

    // Raw RFC 1951 DEFLATE
    return inflateRawDeflate(compressed.data(), compressed.size(), out, error);
}

bool importBytes(
    std::vector<uint8_t> const& data,
    std::filesystem::path const& hintPath,
    ParsedMacro& out,
    std::string& error
) {
    if (data.empty()) {
        error = "Macro file is empty";
        return false;
    }

    std::string filenameLower = toLowerCopy(hintPath.filename().string());
    std::string ext = toLowerCopy(hintPath.extension().string());

    try {
        // 1. Magic-byte dispatch first (authoritative regardless of file extension)
        if (hasMagic(data, "GDR") && data.size() >= 4 && data[3] == 2) {
            out = parseGDR2(data);
            return true;
        }
        if (hasMagic(data, "SILL")) {
            out = parseSilicate2(data);
            return true;
        }
        if (hasMagic(data, "SLC3")) {
            out = parseSilicate3(data);
            return true;
        }
        if (hasMagic(data, "META")) {
            out = parseEchoBinary(data);
            return true;
        }
        if (hasMagic(data, "UVBOT")) {
            out = parseUvBot(data);
            return true;
        }
        if (data.size() >= 16 && std::memcmp(data.data(), kTCMHeader, 16) == 0) {
            out = parseTCBot(data);
            return true;
        }
        if (hasMagic(data, "RPLY")) {
            out = parseReplayBot(data);
            return true;
        }
        if (hasMagic(data, "DDHR")) {
            out = parseDDHOR(data);
            return true;
        }
        if (hasMagic(data, "RE21")) {
            out = parseReplayEngine2(data);
            return true;
        }
        if (hasMagic(data, "RE2")) {
            out = parseReplayEngine2(data);
            return true;
        }
        if (hasMagic(data, "ybot")) {
            out = parseYBot2(data);
            return true;
        }
        if (data.size() >= 4 && std::memcmp(data.data(), "HACK", 4) == 0) {
            out = parseMegaHackBinary(data);
            return true;
        }
        if (data.size() >= 3 && data[0] == 'Z' && data[1] == 'R' && data[2] == 2) {
            out = parseZephyrus(data);
            return true;
        }

        // 2. JSON auto-detection (handles .gdr.json, .mhr.json, .echo.json, .json, .gdr JSON)
        if (auto j = tryParseJson(data)) {
            out = parseJsonReplay(*j, filenameLower);
            return true;
        }

        // 3. Extension-based dispatch
        if (ext == ".gdr") {
            auto msg = json::from_msgpack(data, true, false);
            if (msg.is_discarded() || !msg.is_object()) {
                throw FormatError("Invalid .gdr MessagePack/JSON payload");
            }
            out = parseGdrJsonOrMsgpack(msg, "GDR");
            return true;
        }
        if (ext == ".gdr2") { out = parseGDR2(data); return true; }
        if (ext == ".xd") { out = parseXdBot(data); return true; }
        if (ext == ".tcm") { out = parseTCBot(data); return true; }
        if (ext == ".slc") { out = parseSilicate1(data); return true; }
        if (ext == ".slc2") { out = parseSilicate2(data); return true; }
        if (ext == ".slc3") { out = parseSilicate3(data); return true; }
        if (ext == ".ybot") { out = parseYBot2(data); return true; }
        if (ext == ".ybf") { out = parseYBotFrame(data); return true; }
        if (ext == ".zbf") { out = parseZBotFrame(data); return true; }
        if (ext == ".mhr") { out = parseMegaHackBinary(data); return true; }
        if (ext == ".echo") { out = parseEchoBinary(data); return true; }
        if (ext == ".re") { out = parseReplayEngine1(data); return true; }
        if (ext == ".re2" || ext == ".re21") { out = parseReplayEngine2(data); return true; }
        if (ext == ".re3") { out = parseReplayEngine3(data); return true; }
        if (ext == ".zr") { out = parseZephyrus(data); return true; }
        if (ext == ".ddhor") { out = parseDDHOR(data); return true; }
        if (ext == ".xbot") { out = parseXBotFrame(data); return true; }
        if (ext == ".rbot") { out = parseRBot(data); return true; }
        if (ext == ".replaybot") { out = parseReplayBot(data); return true; }
        if (ext == ".rsh") { out = parseRush(data); return true; }
        if (ext == ".kd") { out = parseKDBot(data); return true; }
        if (ext == ".macro") { out = parseGDMO(data); return true; }
        if (ext == ".uv") { out = parseUvBot(data); return true; }
        if (ext == ".thyst") { out = parseAmethyst(data); return true; }
        if (ext == ".txt") { out = parsePlaintext(data); return true; }
        if (ext == ".cml") { out = parseCML(data); return true; }

        // 4. Generic msgpack GDR fallback
        auto msg = json::from_msgpack(data, true, false);
        if (!msg.is_discarded() && msg.is_object() && msg.contains("inputs")) {
            out = parseGdrJsonOrMsgpack(msg, "GDR");
            return true;
        }

        error = "Unsupported or unrecognized macro format: " + (ext.empty() ? hintPath.filename().string() : ext);
        return false;
    } catch (std::exception const& e) {
        error = e.what();
        return false;
    }
}

bool importFile(
    std::filesystem::path const& path,
    ParsedMacro& out,
    std::string& error
) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        error = "Unable to open macro file: " + path.string();
        return false;
    }
    auto endPos = f.tellg();
    if (endPos <= 0) {
        error = "Macro file is empty: " + path.filename().string();
        return false;
    }
    std::vector<uint8_t> data(static_cast<size_t>(endPos));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
        error = "Failed to read macro file: " + path.filename().string();
        return false;
    }
    return importBytes(data, path, out, error);
}

std::vector<uint8_t> exportGDR2(
    ParsedMacro const& macro,
    bool platformerMode
) {
    std::vector<uint8_t> out;
    out.reserve(256 + macro.inputs.size() * 4);

    bool isPlat = platformerMode;
    for (auto const& in : macro.inputs) {
        if (in.button != 1) {
            isPlat = true;
            break;
        }
    }

    // Magic "GDR" + version 2 + empty inputTag
    out.push_back('G');
    out.push_back('D');
    out.push_back('R');
    writeVarU64(out, 2);
    writeGdr2String(out, "");

    writeGdr2String(out, macro.author);
    writeGdr2String(out, macro.description);

    double fps = normalizeFps(macro.framerate);
    float duration = macro.duration;
    if (duration <= 0.f && !macro.inputs.empty()) {
        duration = static_cast<float>(macro.inputs.back().frame / fps);
    }
    writeBE<float>(out, duration);

    uint64_t gvInt = macro.gameVersion < 100.f
                         ? static_cast<uint64_t>(std::llround(macro.gameVersion * 10000.0))
                         : static_cast<uint64_t>(std::llround(macro.gameVersion));
    writeVarU64(out, gvInt);
    writeBE<double>(out, fps);
    writeVarU64(out, static_cast<uint64_t>(static_cast<uint32_t>(macro.seed)));
    writeVarU64(out, static_cast<uint64_t>(static_cast<uint32_t>(macro.coins)));
    out.push_back(macro.ldm ? 1u : 0u);
    out.push_back(isPlat ? 1u : 0u);

    writeGdr2String(out, macro.botName.empty() ? "xdBot" : macro.botName);
    int botVerInt = 280;
    {
        std::string digits;
        for (char ch : macro.botVersion) {
            if (std::isdigit(static_cast<unsigned char>(ch))) digits.push_back(ch);
        }
        if (auto v = parseInt64Strict(digits)) botVerInt = static_cast<int>(*v);
    }
    writeVarU64(out, static_cast<uint64_t>(std::max(0, botVerInt)));
    writeVarU64(out, macro.levelId);
    writeGdr2String(out, macro.levelName);

    // Extension size (0) & deaths count (0)
    writeVarU64(out, 0);
    writeVarU64(out, 0);

    size_t p1Count = 0;
    for (auto const& in : macro.inputs) {
        if (!in.player2) ++p1Count;
    }
    writeVarU64(out, macro.inputs.size());
    writeVarU64(out, p1Count);

    // P1 inputs then P2 inputs (delta-encoded)
    uint64_t prev = 0;
    for (auto const& in : macro.inputs) {
        if (in.player2) continue;
        uint64_t f = std::max<uint64_t>(prev, in.frame);
        uint64_t delta = f - prev;
        prev = f;
        uint64_t packed = isPlat
                              ? ((delta << 3) | ((static_cast<uint64_t>(sanitizeButton(in.button)) & 3u) << 1) | (in.down ? 1u : 0u))
                              : ((delta << 1) | (in.down ? 1u : 0u));
        writeVarU64(out, packed);
    }

    prev = 0;
    for (auto const& in : macro.inputs) {
        if (!in.player2) continue;
        uint64_t f = std::max<uint64_t>(prev, in.frame);
        uint64_t delta = f - prev;
        prev = f;
        uint64_t packed = isPlat
                              ? ((delta << 3) | ((static_cast<uint64_t>(sanitizeButton(in.button)) & 3u) << 1) | (in.down ? 1u : 0u))
                              : ((delta << 1) | (in.down ? 1u : 0u));
        writeVarU64(out, packed);
    }

    return out;
}

} // namespace MacroFormats
