#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace yland {

namespace detail {

class BitReader {
public:
    BitReader(const uint8_t* data, size_t size)
        : m_data(data), m_size(size) {}

    bool ReadBits(int n, uint32_t& out) {
        if (n == 0) {
            out = 0;
            return true;
        }
        while (m_bitCount < n) {
            if (m_bytePos >= m_size) {
                return false;
            }
            m_bitBuf |= static_cast<uint32_t>(m_data[m_bytePos++]) << m_bitCount;
            m_bitCount += 8;
        }
        out = m_bitBuf & ((1u << n) - 1u);
        m_bitBuf >>= n;
        m_bitCount -= n;
        return true;
    }

    void AlignToByte() {
        const int discard = m_bitCount & 7;
        m_bitBuf >>= discard;
        m_bitCount -= discard;
        // Rewind whole bytes buffered in bitBuf so direct byte reads stay aligned
        const size_t wholeBytes = static_cast<size_t>(m_bitCount / 8);
        m_bytePos -= wholeBytes;
        m_bitBuf = 0;
        m_bitCount = 0;
    }

    bool ReadAlignedBytes(uint8_t* dst, size_t count) {
        if (count > m_size - m_bytePos) {
            return false;
        }
        if (count > 0) {
            std::memcpy(dst, m_data + m_bytePos, count);
            m_bytePos += count;
        }
        return true;
    }

private:
    const uint8_t* m_data = nullptr;
    size_t m_size = 0;
    size_t m_bytePos = 0;
    uint32_t m_bitBuf = 0;
    int m_bitCount = 0;
};

struct HuffmanTable {
    static constexpr int kMaxBits = 15;
    static constexpr int kMaxSymbols = 320;

    int count[kMaxBits + 1]{};
    uint16_t symbols[kMaxSymbols]{};
    int maxLen = 0;

    bool Build(const uint8_t* lengths, int numSymbols) {
        if (numSymbols < 0 || numSymbols > kMaxSymbols) {
            return false;
        }
        std::memset(count, 0, sizeof(count));
        maxLen = 0;
        for (int i = 0; i < numSymbols; ++i) {
            const uint8_t len = lengths[i];
            if (len > kMaxBits) {
                return false;
            }
            if (len > 0) {
                ++count[len];
                if (len > maxLen) {
                    maxLen = len;
                }
            }
        }
        if (maxLen == 0) {
            return true; // Valid for an unused distance table
        }

        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) {
                return false; // Over-subscribed Huffman tree
            }
        }

        int offs[kMaxBits + 1]{};
        for (int len = 1; len < kMaxBits; ++len) {
            offs[len + 1] = offs[len] + count[len];
        }
        for (int sym = 0; sym < numSymbols; ++sym) {
            const uint8_t len = lengths[sym];
            if (len > 0) {
                symbols[offs[len]++] = static_cast<uint16_t>(sym);
            }
        }
        return true;
    }

    bool Decode(BitReader& br, int& outSym) const {
        if (maxLen == 0) {
            return false;
        }
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= maxLen; ++len) {
            uint32_t bit = 0;
            if (!br.ReadBits(1, bit)) {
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

inline bool DecodeHuffmanBlock(
    BitReader& br,
    const HuffmanTable& litLenTable,
    const HuffmanTable& distTable,
    std::vector<uint8_t>& out,
    size_t maxOutBytes
) {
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

    for (;;) {
        int sym = 0;
        if (!litLenTable.Decode(br, sym)) {
            return false;
        }
        if (sym < 256) {
            if (out.size() >= maxOutBytes) {
                return false;
            }
            out.push_back(static_cast<uint8_t>(sym));
        } else if (sym == 256) {
            return true;
        } else if (sym <= 285) {
            const int lenIdx = sym - 257;
            uint32_t extra = 0;
            if (!br.ReadBits(kLenExtra[lenIdx], extra)) {
                return false;
            }
            const size_t length = static_cast<size_t>(kLenBase[lenIdx]) + extra;

            int distSym = 0;
            if (!distTable.Decode(br, distSym) || distSym < 0 || distSym > 29) {
                return false;
            }
            uint32_t distExtra = 0;
            if (!br.ReadBits(kDistExtra[distSym], distExtra)) {
                return false;
            }
            const size_t dist = static_cast<size_t>(kDistBase[distSym]) + distExtra;
            if (dist == 0 || dist > out.size() || length > maxOutBytes - out.size()) {
                return false;
            }
            // Byte-by-byte copy handles overlapping RLE distances (dist < length)
            for (size_t i = 0; i < length; ++i) {
                out.push_back(out[out.size() - dist]);
            }
        } else {
            return false;
        }
    }
}

} // namespace detail

// RFC 1951 raw DEFLATE decompressor
inline bool TinyInflate(
    const uint8_t* src,
    size_t srcLen,
    std::vector<uint8_t>& out,
    size_t maxOutBytes = 512 * 1024
) {
    out.clear();
    if (!src || srcLen == 0) {
        return false;
    }

    detail::BitReader br(src, srcLen);
    uint32_t isFinal = 0;

    do {
        uint32_t btype = 0;
        if (!br.ReadBits(1, isFinal) || !br.ReadBits(2, btype)) {
            return false;
        }

        if (btype == 0) {
            // Stored (uncompressed) block
            br.AlignToByte();
            uint8_t hdr[4]{};
            if (!br.ReadAlignedBytes(hdr, 4)) {
                return false;
            }
            const uint16_t len = static_cast<uint16_t>(hdr[0] | (static_cast<uint16_t>(hdr[1]) << 8));
            const uint16_t nlen = static_cast<uint16_t>(hdr[2] | (static_cast<uint16_t>(hdr[3]) << 8));
            if (static_cast<uint16_t>(len ^ 0xFFFFu) != nlen) {
                return false;
            }
            if (len > maxOutBytes - out.size()) {
                return false;
            }
            const size_t prevSize = out.size();
            out.resize(prevSize + len);
            if (!br.ReadAlignedBytes(out.data() + prevSize, len)) {
                return false;
            }
        } else if (btype == 1) {
            // Fixed Huffman block
            uint8_t litLengths[288]{};
            for (int i = 0; i <= 143; ++i) litLengths[i] = 8;
            for (int i = 144; i <= 255; ++i) litLengths[i] = 9;
            for (int i = 256; i <= 279; ++i) litLengths[i] = 7;
            for (int i = 280; i <= 287; ++i) litLengths[i] = 8;
            uint8_t distLengths[32]{};
            for (int i = 0; i < 32; ++i) distLengths[i] = 5;

            detail::HuffmanTable litTable, distTable;
            if (!litTable.Build(litLengths, 288) || !distTable.Build(distLengths, 32)) {
                return false;
            }
            if (!detail::DecodeHuffmanBlock(br, litTable, distTable, out, maxOutBytes)) {
                return false;
            }
        } else if (btype == 2) {
            // Dynamic Huffman block
            uint32_t hlitBits = 0, hdistBits = 0, hclenBits = 0;
            if (!br.ReadBits(5, hlitBits) || !br.ReadBits(5, hdistBits) || !br.ReadBits(4, hclenBits)) {
                return false;
            }
            const int hlit = static_cast<int>(hlitBits) + 257;
            const int hdist = static_cast<int>(hdistBits) + 1;
            const int hclen = static_cast<int>(hclenBits) + 4;
            if (hlit > 286 || hdist > 30) {
                return false;
            }

            static constexpr uint8_t kOrder[19] = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
            };
            uint8_t codeLenLengths[19]{};
            for (int i = 0; i < hclen; ++i) {
                uint32_t bits = 0;
                if (!br.ReadBits(3, bits)) {
                    return false;
                }
                codeLenLengths[kOrder[i]] = static_cast<uint8_t>(bits);
            }

            detail::HuffmanTable codeLenTable;
            if (!codeLenTable.Build(codeLenLengths, 19)) {
                return false;
            }

            const int totalCodes = hlit + hdist;
            uint8_t lengths[320]{};
            int idx = 0;
            while (idx < totalCodes) {
                int sym = 0;
                if (!codeLenTable.Decode(br, sym)) {
                    return false;
                }
                if (sym < 16) {
                    lengths[idx++] = static_cast<uint8_t>(sym);
                } else if (sym == 16) {
                    if (idx == 0) {
                        return false;
                    }
                    uint32_t rep = 0;
                    if (!br.ReadBits(2, rep)) {
                        return false;
                    }
                    const int count = static_cast<int>(rep) + 3;
                    if (idx + count > totalCodes) {
                        return false;
                    }
                    const uint8_t prev = lengths[idx - 1];
                    for (int k = 0; k < count; ++k) {
                        lengths[idx++] = prev;
                    }
                } else if (sym == 17) {
                    uint32_t rep = 0;
                    if (!br.ReadBits(3, rep)) {
                        return false;
                    }
                    const int count = static_cast<int>(rep) + 3;
                    if (idx + count > totalCodes) {
                        return false;
                    }
                    for (int k = 0; k < count; ++k) {
                        lengths[idx++] = 0;
                    }
                } else if (sym == 18) {
                    uint32_t rep = 0;
                    if (!br.ReadBits(7, rep)) {
                        return false;
                    }
                    const int count = static_cast<int>(rep) + 11;
                    if (idx + count > totalCodes) {
                        return false;
                    }
                    for (int k = 0; k < count; ++k) {
                        lengths[idx++] = 0;
                    }
                } else {
                    return false;
                }
            }

            detail::HuffmanTable litTable, distTable;
            if (!litTable.Build(lengths, hlit) || !distTable.Build(lengths + hlit, hdist)) {
                return false;
            }
            if (!detail::DecodeHuffmanBlock(br, litTable, distTable, out, maxOutBytes)) {
                return false;
            }
        } else {
            return false; // Reserved BTYPE == 3
        }
    } while (isFinal == 0);

    return true;
}

// RFC 1950 ZLIB stream wrapper around raw DEFLATE
inline bool ZlibDecompress(
    const uint8_t* src,
    size_t srcLen,
    std::vector<uint8_t>& out,
    size_t maxOutBytes = 512 * 1024
) {
    out.clear();
    if (!src || srcLen < 6) {
        return false;
    }
    const uint8_t cmf = src[0];
    const uint8_t flg = src[1];
    if ((cmf & 0x0Fu) != 8u) {
        return false; // Must be DEFLATE
    }
    if ((((static_cast<uint32_t>(cmf) << 8) | flg) % 31u) != 0u) {
        return false; // Header check failed
    }
    const size_t hdrLen = 2u + ((flg & 0x20u) ? 4u : 0u);
    if (srcLen <= hdrLen + 4u) {
        return false;
    }
    return TinyInflate(src + hdrLen, srcLen - hdrLen - 4u, out, maxOutBytes);
}

} // namespace yland
