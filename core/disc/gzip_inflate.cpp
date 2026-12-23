#include "turismo/disc_reader.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace turismo {
namespace {

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t bytePos = 0;
    uint32_t bitBuf = 0;
    int bitCount = 0;

    bool ensure(int n) {
        while (bitCount < n) {
            if (bytePos >= size) {
                return false;
            }
            bitBuf |= static_cast<uint32_t>(data[bytePos++]) << bitCount;
            bitCount += 8;
        }
        return true;
    }

    bool readBits(int n, uint32_t& out) {
        if (n == 0) {
            out = 0;
            return true;
        }
        if (!ensure(n)) {
            return false;
        }
        out = bitBuf & ((1u << n) - 1u);
        bitBuf >>= n;
        bitCount -= n;
        return true;
    }

    void alignByte() {
        const int drop = bitCount & 7;
        bitBuf >>= drop;
        bitCount -= drop;
    }

    bool readBytes(uint8_t* dst, size_t n) {
        alignByte();
        while (n > 0 && bitCount >= 8) {
            *dst++ = static_cast<uint8_t>(bitBuf & 0xFFu);
            bitBuf >>= 8;
            bitCount -= 8;
            --n;
        }
        if (bytePos + n > size) {
            return false;
        }
        if (n > 0) {
            std::memcpy(dst, data + bytePos, n);
            bytePos += n;
        }
        return true;
    }
};

struct HuffTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::array<int, kMaxBits + 1> offset{};
    std::vector<int> symbols;

    bool build(const int* lengths, int numSyms) {
        count.fill(0);
        for (int i = 0; i < numSyms; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits) {
                return false;
            }
            count[lengths[i]]++;
        }
        if (count[0] == numSyms) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) {
                return false;
            }
        }
        offset[1] = 0;
        for (int len = 1; len < kMaxBits; ++len) {
            offset[len + 1] = offset[len] + count[len];
        }
        symbols.assign(numSyms, 0);
        for (int sym = 0; sym < numSyms; ++sym) {
            if (lengths[sym] != 0) {
                symbols[offset[lengths[sym]]++] = sym;
            }
        }
        return true;
    }

    bool decode(BitReader& br, int& outSym) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t bit = 0;
            if (!br.readBits(1, bit)) {
                return false;
            }
            code |= static_cast<int>(bit);
            const int cnt = count[len];
            if (code - cnt < first) {
                outSym = symbols[index + (code - first)];
                return true;
            }
            index += cnt;
            first += cnt;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

bool inflateDeflate(BitReader& br, std::vector<uint8_t>& out) {
    static constexpr std::array<int, 29> kLenBase = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr std::array<int, 29> kLenExtra = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr std::array<int, 30> kDistBase = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static constexpr std::array<int, 30> kDistExtra = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static constexpr std::array<int, 19> kCodeOrder = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    uint32_t bfinal = 0;
    do {
        uint32_t btype = 0;
        if (!br.readBits(1, bfinal) || !br.readBits(2, btype)) {
            return false;
        }
        if (btype == 0) {
            uint8_t hdr[4]{};
            if (!br.readBytes(hdr, 4)) {
                return false;
            }
            const uint16_t len = static_cast<uint16_t>(hdr[0] | (hdr[1] << 8));
            const uint16_t nlen = static_cast<uint16_t>(hdr[2] | (hdr[3] << 8));
            if (static_cast<uint16_t>(len ^ 0xFFFFu) != nlen) {
                return false;
            }
            const size_t oldSz = out.size();
            out.resize(oldSz + len);
            if (!br.readBytes(out.data() + oldSz, len)) {
                return false;
            }
        } else if (btype == 1 || btype == 2) {
            HuffTable litTable, distTable;
            if (btype == 1) {
                std::array<int, 288> litLens{};
                for (int i = 0; i <= 143; ++i) litLens[i] = 8;
                for (int i = 144; i <= 255; ++i) litLens[i] = 9;
                for (int i = 256; i <= 279; ++i) litLens[i] = 7;
                for (int i = 280; i <= 287; ++i) litLens[i] = 8;
                std::array<int, 32> distLens{};
                distLens.fill(5);
                if (!litTable.build(litLens.data(), 288) ||
                    !distTable.build(distLens.data(), 32)) {
                    return false;
                }
            } else {
                uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!br.readBits(5, hlit) || !br.readBits(5, hdist) || !br.readBits(4, hclen)) {
                    return false;
                }
                const int nLit = static_cast<int>(hlit) + 257;
                const int nDist = static_cast<int>(hdist) + 1;
                const int nCode = static_cast<int>(hclen) + 4;
                if (nLit > 286 || nDist > 30) {
                    return false;
                }
                std::array<int, 19> codeLens{};
                for (int i = 0; i < nCode; ++i) {
                    uint32_t v = 0;
                    if (!br.readBits(3, v)) {
                        return false;
                    }
                    codeLens[kCodeOrder[i]] = static_cast<int>(v);
                }
                HuffTable codeTable;
                if (!codeTable.build(codeLens.data(), 19)) {
                    return false;
                }
                std::vector<int> lengths(static_cast<size_t>(nLit + nDist), 0);
                int idx = 0;
                while (idx < nLit + nDist) {
                    int sym = 0;
                    if (!codeTable.decode(br, sym)) {
                        return false;
                    }
                    if (sym < 16) {
                        lengths[idx++] = sym;
                    } else {
                        int rep = 0;
                        int val = 0;
                        uint32_t extra = 0;
                        if (sym == 16) {
                            if (idx == 0 || !br.readBits(2, extra)) return false;
                            val = lengths[idx - 1];
                            rep = 3 + static_cast<int>(extra);
                        } else if (sym == 17) {
                            if (!br.readBits(3, extra)) return false;
                            rep = 3 + static_cast<int>(extra);
                        } else if (sym == 18) {
                            if (!br.readBits(7, extra)) return false;
                            rep = 11 + static_cast<int>(extra);
                        } else {
                            return false;
                        }
                        if (idx + rep > nLit + nDist) {
                            return false;
                        }
                        while (rep-- > 0) {
                            lengths[idx++] = val;
                        }
                    }
                }
                if (!litTable.build(lengths.data(), nLit) ||
                    !distTable.build(lengths.data() + nLit, nDist)) {
                    return false;
                }
            }

            for (;;) {
                int sym = 0;
                if (!litTable.decode(br, sym)) {
                    return false;
                }
                if (sym < 256) {
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    const int lenIdx = sym - 257;
                    if (lenIdx < 0 || lenIdx >= 29) {
                        return false;
                    }
                    uint32_t extra = 0;
                    if (!br.readBits(kLenExtra[lenIdx], extra)) {
                        return false;
                    }
                    const int matchLen = kLenBase[lenIdx] + static_cast<int>(extra);

                    int distSym = 0;
                    if (!distTable.decode(br, distSym) || distSym < 0 || distSym >= 30) {
                        return false;
                    }
                    uint32_t distExtra = 0;
                    if (!br.readBits(kDistExtra[distSym], distExtra)) {
                        return false;
                    }
                    const size_t dist = static_cast<size_t>(kDistBase[distSym] + static_cast<int>(distExtra));
                    if (dist == 0 || dist > out.size()) {
                        return false;
                    }
                    for (int k = 0; k < matchLen; ++k) {
                        out.push_back(out[out.size() - dist]);
                    }
                }
            }
        } else {
            return false;
        }
    } while (!bfinal);

    return true;
}

}  // namespace

bool decompressGzip(std::span<const uint8_t> input, std::vector<uint8_t>& output) {
    output.clear();
    if (input.size() < 18 || input[0] != 0x1Fu || input[1] != 0x8Bu || input[2] != 0x08u) {
        return false;
    }
    const uint8_t flg = input[3];
    size_t pos = 10;
    if (flg & 0x04u) {  // FEXTRA
        if (pos + 2 > input.size()) return false;
        const uint16_t xlen = static_cast<uint16_t>(input[pos] | (input[pos + 1] << 8));
        pos += 2 + xlen;
    }
    if (flg & 0x08u) {  // FNAME
        while (pos < input.size() && input[pos] != 0) ++pos;
        ++pos;
    }
    if (flg & 0x10u) {  // FCOMMENT
        while (pos < input.size() && input[pos] != 0) ++pos;
        ++pos;
    }
    if (flg & 0x02u) {  // FHCRC
        pos += 2;
    }
    if (pos + 8 > input.size()) {
        return false;
    }

    const uint32_t isize = static_cast<uint32_t>(
        input[input.size() - 4] |
        (input[input.size() - 3] << 8) |
        (input[input.size() - 2] << 16) |
        (input[input.size() - 1] << 24));
    if (isize > 0 && isize <= 32u * 1024u * 1024u) {
        output.reserve(isize);
    }

    BitReader br{input.data() + pos, input.size() - pos - 8};
    return inflateDeflate(br, output);
}

}  // namespace turismo
