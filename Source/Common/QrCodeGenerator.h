#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace tracks {

// Pure C++17 ISO/IEC 18004 QR Code generator (Byte mode, EC Level L, Versions 1-5: up to 106 bytes).
// Zero external dependencies; ideal for encoding LAN URLs like "http://192.168.1.42:8090/views".
struct QrCodeMatrix {
    int size = 0; // Width & height in modules (21, 25, 29, 33, or 37)
    int version = 0;
    std::vector<uint8_t> modules; // Row-major size*size: 1 = dark, 0 = light

    bool empty() const { return size <= 0 || modules.empty(); }

    bool getModule(int x, int y) const {
        if (x < 0 || y < 0 || x >= size || y >= size) return false;
        return modules[static_cast<size_t>(y * size + x)] != 0;
    }
};

class QrCodeGenerator {
public:
    static QrCodeMatrix encodeText(const std::string& text) {
        struct VersionSpec {
            int version;
            int size;
            int dataCodewords;
            int ecCodewords;
            int alignCenter; // 0 if none, else single alignment center (size - 7)
        };
        // Exact ISO/IEC 18004 EC Level L tables for Versions 1-5 (each uses 1 single RS block)
        static constexpr std::array<VersionSpec, 5> kVersions = {{
            { 1, 21,  19,  7,  0 },
            { 2, 25,  34, 10, 18 },
            { 3, 29,  55, 15, 22 },
            { 4, 33,  80, 20, 26 },
            { 5, 37, 108, 26, 30 }
        }};

        const int byteLen = static_cast<int>(text.size());
        // Byte mode header = 4 mode bits + 8 length bits = 12 bits; fits if (12 + 8*len) <= 8*dataCodewords
        // => byteLen <= dataCodewords - 2
        const VersionSpec* spec = nullptr;
        for (const auto& v : kVersions) {
            if (byteLen <= v.dataCodewords - 2) {
                spec = &v;
                break;
            }
        }
        if (!spec) {
            return {};
        }

        // 1. Build Byte-Mode data bitstream
        std::vector<uint8_t> bits;
        bits.reserve(static_cast<size_t>(spec->dataCodewords * 8));
        auto appendBits = [&](uint32_t val, int count) {
            for (int i = count - 1; i >= 0; --i) {
                bits.push_back(static_cast<uint8_t>((val >> i) & 1u));
            }
        };

        appendBits(0b0100u, 4); // Byte mode indicator
        appendBits(static_cast<uint32_t>(byteLen), 8);
        for (unsigned char ch : text) {
            appendBits(static_cast<uint32_t>(ch), 8);
        }

        const int capacityBits = spec->dataCodewords * 8;
        const int termBits = std::min(4, capacityBits - static_cast<int>(bits.size()));
        appendBits(0u, termBits);
        while (bits.size() % 8 != 0) {
            bits.push_back(0u);
        }

        std::vector<uint8_t> dataCodewords;
        dataCodewords.reserve(static_cast<size_t>(spec->dataCodewords));
        for (size_t i = 0; i < bits.size(); i += 8) {
            uint8_t b = 0;
            for (int k = 0; k < 8; ++k) {
                b = static_cast<uint8_t>((b << 1) | bits[i + static_cast<size_t>(k)]);
            }
            dataCodewords.push_back(b);
        }
        static constexpr uint8_t kPadBytes[2] = { 0xEC, 0x11 };
        int padIdx = 0;
        while (static_cast<int>(dataCodewords.size()) < spec->dataCodewords) {
            dataCodewords.push_back(kPadBytes[padIdx & 1]);
            ++padIdx;
        }

        // 2. Compute Reed-Solomon error correction codewords in GF(256) (poly 0x11D)
        const std::vector<uint8_t> ecCodewords = computeReedSolomon(dataCodewords, spec->ecCodewords);

        std::vector<uint8_t> allCodewords;
        allCodewords.reserve(dataCodewords.size() + ecCodewords.size());
        allCodewords.insert(allCodewords.end(), dataCodewords.begin(), dataCodewords.end());
        allCodewords.insert(allCodewords.end(), ecCodewords.begin(), ecCodewords.end());

        // 3. Draw fixed function patterns
        const int sz = spec->size;
        std::vector<uint8_t> base(static_cast<size_t>(sz * sz), 0);
        std::vector<uint8_t> isFunc(static_cast<size_t>(sz * sz), 0);

        auto setFunc = [&](int x, int y, bool dark) {
            if (x < 0 || y < 0 || x >= sz || y >= sz) return;
            const size_t idx = static_cast<size_t>(y * sz + x);
            base[idx] = dark ? 1 : 0;
            isFunc[idx] = 1;
        };

        auto drawFinder = [&](int cx, int cy) {
            for (int dy = -4; dy <= 4; ++dy) {
                for (int dx = -4; dx <= 4; ++dx) {
                    const int x = cx + dx;
                    const int y = cy + dy;
                    if (x < 0 || y < 0 || x >= sz || y >= sz) continue;
                    const int dist = std::max(std::abs(dx), std::abs(dy));
                    const bool dark = (dist != 2 && dist != 4);
                    setFunc(x, y, dark);
                }
            }
        };

        drawFinder(3, 3);
        drawFinder(sz - 4, 3);
        drawFinder(3, sz - 4);

        // Timing patterns
        for (int i = 0; i < sz; ++i) {
            if (!isFunc[static_cast<size_t>(6 * sz + i)]) {
                setFunc(i, 6, (i % 2) == 0);
            }
            if (!isFunc[static_cast<size_t>(i * sz + 6)]) {
                setFunc(6, i, (i % 2) == 0);
            }
        }

        // Single alignment pattern for Versions 2-5
        if (spec->alignCenter > 0) {
            const int ac = spec->alignCenter;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    const int dist = std::max(std::abs(dx), std::abs(dy));
                    setFunc(ac + dx, ac + dy, dist != 1);
                }
            }
        }

        // Reserve format information areas + fixed dark module
        for (int i = 0; i <= 8; ++i) {
            if (i != 6) {
                setFunc(8, i, false);
                setFunc(i, 8, false);
            }
        }
        for (int i = 0; i < 8; ++i) {
            setFunc(sz - 1 - i, 8, false);
        }
        for (int i = 0; i < 7; ++i) {
            setFunc(8, sz - 1 - i, false);
        }
        setFunc(8, sz - 8, true); // Always-dark module

        // 4. Place data + EC bits in standard zigzag order
        size_t bitIndex = 0;
        const size_t totalDataBits = allCodewords.size() * 8;
        bool upward = true;
        for (int right = sz - 1; right >= 1; right -= 2) {
            if (right == 6) right = 5; // Skip vertical timing column
            for (int step = 0; step < sz; ++step) {
                const int y = upward ? (sz - 1 - step) : step;
                for (int dx = 0; dx < 2; ++dx) {
                    const int x = right - dx;
                    const size_t idx = static_cast<size_t>(y * sz + x);
                    if (isFunc[idx]) continue;
                    bool dark = false;
                    if (bitIndex < totalDataBits) {
                        const uint8_t cw = allCodewords[bitIndex >> 3];
                        dark = ((cw >> (7 - (bitIndex & 7))) & 1u) != 0;
                        ++bitIndex;
                    }
                    base[idx] = dark ? 1 : 0;
                }
            }
            upward = !upward;
        }

        // 5. Evaluate all 8 mask patterns and choose the lowest-penalty mask
        int bestMask = 0;
        int bestPenalty = 1 << 30;
        std::vector<uint8_t> bestModules;

        for (int mask = 0; mask < 8; ++mask) {
            std::vector<uint8_t> candidate = base;
            applyMask(candidate, isFunc, sz, mask);
            writeFormatBits(candidate, sz, mask);
            const int pen = computePenaltyScore(candidate, sz);
            if (pen < bestPenalty) {
                bestPenalty = pen;
                bestMask = mask;
                bestModules = std::move(candidate);
            }
        }
        (void)bestMask;

        QrCodeMatrix out;
        out.size = sz;
        out.version = spec->version;
        out.modules = std::move(bestModules);
        return out;
    }

private:
    static uint8_t gfMul(uint8_t a, uint8_t b) {
        uint8_t res = 0;
        for (int i = 0; i < 8; ++i) {
            if (b & 1u) res ^= a;
            const bool hi = (a & 0x80u) != 0;
            a = static_cast<uint8_t>(a << 1);
            if (hi) a ^= 0x1Du; // x^8 + x^4 + x^3 + x^2 + 1
            b = static_cast<uint8_t>(b >> 1);
        }
        return res;
    }

    static std::vector<uint8_t> computeReedSolomon(const std::vector<uint8_t>& data, int degree) {
        // Generator polynomial coefficients (highest-degree leading 1 omitted, length = degree)
        std::vector<uint8_t> gen(static_cast<size_t>(degree), 0);
        gen[static_cast<size_t>(degree - 1)] = 1;
        uint8_t root = 1;
        for (int i = 0; i < degree; ++i) {
            for (int j = 0; j < degree; ++j) {
                gen[static_cast<size_t>(j)] = gfMul(gen[static_cast<size_t>(j)], root);
                if (j + 1 < degree) {
                    gen[static_cast<size_t>(j)] ^= gen[static_cast<size_t>(j + 1)];
                }
            }
            root = gfMul(root, 0x02u);
        }

        std::vector<uint8_t> rem(static_cast<size_t>(degree), 0);
        for (uint8_t b : data) {
            const uint8_t factor = static_cast<uint8_t>(b ^ rem[0]);
            rem.erase(rem.begin());
            rem.push_back(0);
            for (int j = 0; j < degree; ++j) {
                rem[static_cast<size_t>(j)] ^= gfMul(gen[static_cast<size_t>(j)], factor);
            }
        }
        return rem;
    }

    static bool maskCondition(int mask, int x, int y) {
        switch (mask) {
            case 0: return ((x + y) % 2) == 0;
            case 1: return (y % 2) == 0;
            case 2: return (x % 3) == 0;
            case 3: return ((x + y) % 3) == 0;
            case 4: return (((y / 2) + (x / 3)) % 2) == 0;
            case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
            case 6: return ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0;
            case 7: return ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0;
            default: return false;
        }
    }

    static void applyMask(std::vector<uint8_t>& mods, const std::vector<uint8_t>& isFunc, int sz, int mask) {
        for (int y = 0; y < sz; ++y) {
            for (int x = 0; x < sz; ++x) {
                const size_t idx = static_cast<size_t>(y * sz + x);
                if (!isFunc[idx] && maskCondition(mask, x, y)) {
                    mods[idx] ^= 1u;
                }
            }
        }
    }

    static void writeFormatBits(std::vector<uint8_t>& mods, int sz, int mask) {
        // EC Level L format indicator = 0b01
        const uint32_t data = (0b01u << 3) | static_cast<uint32_t>(mask & 7);
        uint32_t rem = data;
        for (int i = 0; i < 10; ++i) {
            rem = (rem << 1) ^ (((rem >> 9) & 1u) * 0x537u);
        }
        const uint32_t bits = ((data << 10) | rem) ^ 0x5412u;

        auto setBit = [&](int x, int y, int bitPos) {
            mods[static_cast<size_t>(y * sz + x)] = static_cast<uint8_t>((bits >> bitPos) & 1u);
        };

        // First copy around top-left finder
        for (int i = 0; i <= 5; ++i) setBit(8, i, i);
        setBit(8, 7, 6);
        setBit(8, 8, 7);
        setBit(7, 8, 8);
        for (int i = 9; i < 15; ++i) setBit(14 - i, 8, i);

        // Second copy split across top-right & bottom-left finders
        for (int i = 0; i < 8; ++i) setBit(sz - 1 - i, 8, i);
        for (int i = 8; i < 15; ++i) setBit(8, sz - 15 + i, i);
        mods[static_cast<size_t>((sz - 8) * sz + 8)] = 1; // Always-dark module
    }

    static int computePenaltyScore(const std::vector<uint8_t>& mods, int sz) {
        int score = 0;
        auto at = [&](int x, int y) -> uint8_t {
            return mods[static_cast<size_t>(y * sz + x)];
        };

        // N1: adjacent same-color runs >= 5 in rows and columns
        for (int y = 0; y < sz; ++y) {
            int runLen = 1;
            for (int x = 1; x < sz; ++x) {
                if (at(x, y) == at(x - 1, y)) {
                    ++runLen;
                    if (runLen == 5) score += 3;
                    else if (runLen > 5) score += 1;
                } else {
                    runLen = 1;
                }
            }
        }
        for (int x = 0; x < sz; ++x) {
            int runLen = 1;
            for (int y = 1; y < sz; ++y) {
                if (at(x, y) == at(x, y - 1)) {
                    ++runLen;
                    if (runLen == 5) score += 3;
                    else if (runLen > 5) score += 1;
                } else {
                    runLen = 1;
                }
            }
        }

        // N2: 2x2 blocks of same color
        for (int y = 0; y + 1 < sz; ++y) {
            for (int x = 0; x + 1 < sz; ++x) {
                const uint8_t c = at(x, y);
                if (c == at(x + 1, y) && c == at(x, y + 1) && c == at(x + 1, y + 1)) {
                    score += 3;
                }
            }
        }

        // N4: balance of dark modules vs 50%
        int darkCount = 0;
        for (uint8_t m : mods) darkCount += m;
        const int total = sz * sz;
        const int k = std::abs(darkCount * 20 - total * 10) / total;
        score += k * 10;
        return score;
    }
};

} // namespace tracks
