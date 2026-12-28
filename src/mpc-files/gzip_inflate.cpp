#include "mpc-files/gzip_inflate.hpp"

#include <algorithm>
#include <cstring>

namespace cratebridge {

namespace {

struct BitReader {
  const std::uint8_t* data = nullptr;
  std::size_t size = 0;
  std::size_t pos = 0;
  std::uint32_t bitbuf = 0;
  int bitcnt = 0;

  bool ensure(int n) {
    while (bitcnt < n) {
      if (pos >= size) return false;
      bitbuf |= static_cast<std::uint32_t>(data[pos++]) << bitcnt;
      bitcnt += 8;
    }
    return true;
  }

  std::uint32_t read_bits(int n, bool& ok) {
    if (n == 0) return 0;
    if (!ensure(n)) {
      ok = false;
      return 0;
    }
    std::uint32_t v = bitbuf & ((1u << n) - 1u);
    bitbuf >>= n;
    bitcnt -= n;
    return v;
  }

  void align_byte() {
    int drop = bitcnt & 7;
    bitbuf >>= drop;
    bitcnt -= drop;
  }

  bool read_bytes(std::uint8_t* dst, std::size_t count) {
    align_byte();
    while (bitcnt >= 8 && count > 0) {
      *dst++ = static_cast<std::uint8_t>(bitbuf & 0xFFu);
      bitbuf >>= 8;
      bitcnt -= 8;
      --count;
    }
    if (pos + count > size) return false;
    if (count > 0) {
      std::memcpy(dst, data + pos, count);
      pos += count;
    }
    return true;
  }
};

struct HuffTable {
  static constexpr int kMaxBits = 15;
  int count[kMaxBits + 1]{};
  std::vector<int> symbols;

  bool build(const int* lengths, int num_syms) {
    std::fill(std::begin(count), std::end(count), 0);
    for (int i = 0; i < num_syms; ++i) {
      if (lengths[i] < 0 || lengths[i] > kMaxBits) return false;
      ++count[lengths[i]];
    }
    if (count[0] == num_syms) {
      symbols.clear();
      return true;
    }
    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
      left <<= 1;
      left -= count[len];
      if (left < 0) return false;
    }
    int offs[kMaxBits + 1]{};
    for (int len = 1; len < kMaxBits; ++len) {
      offs[len + 1] = offs[len] + count[len];
    }
    symbols.assign(static_cast<std::size_t>(num_syms), 0);
    for (int sym = 0; sym < num_syms; ++sym) {
      if (lengths[sym] != 0) {
        symbols[static_cast<std::size_t>(offs[lengths[sym]]++)] = sym;
      }
    }
    return true;
  }

  int decode(BitReader& br, bool& ok) const {
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
      code |= static_cast<int>(br.read_bits(1, ok));
      if (!ok) return -1;
      int cnt = count[len];
      if (code - cnt < first) {
        std::size_t pos = static_cast<std::size_t>(index + (code - first));
        if (pos >= symbols.size()) {
          ok = false;
          return -1;
        }
        return symbols[pos];
      }
      index += cnt;
      first += cnt;
      first <<= 1;
      code <<= 1;
    }
    ok = false;
    return -1;
  }
};

bool decode_huff_codes(BitReader& br, const HuffTable& litlen,
                       const HuffTable& dist, std::vector<std::uint8_t>& out,
                       std::size_t max_out_bytes) {
  static constexpr int kLenBase[29] = {
      3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
      35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  static constexpr int kLenExtra[29] = {
      0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
      3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static constexpr int kDistBase[30] = {
      1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
      257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
      8193, 12289, 16385, 24577};
  static constexpr int kDistExtra[30] = {
      0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
      7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

  bool ok = true;
  for (;;) {
    int sym = litlen.decode(br, ok);
    if (!ok || sym < 0) return false;
    if (sym < 256) {
      if (out.size() >= max_out_bytes) return false;
      out.push_back(static_cast<std::uint8_t>(sym));
    } else if (sym == 256) {
      return true;
    } else {
      sym -= 257;
      if (sym < 0 || sym >= 29) return false;
      int length = kLenBase[sym] + static_cast<int>(br.read_bits(kLenExtra[sym], ok));
      if (!ok) return false;
      int dsym = dist.decode(br, ok);
      if (!ok || dsym < 0 || dsym >= 30) return false;
      int distance = kDistBase[dsym] + static_cast<int>(br.read_bits(kDistExtra[dsym], ok));
      if (!ok || distance <= 0 || static_cast<std::size_t>(distance) > out.size()) return false;
      if (out.size() + static_cast<std::size_t>(length) > max_out_bytes) return false;
      for (int i = 0; i < length; ++i) {
        std::uint8_t b = out[out.size() - static_cast<std::size_t>(distance)];
        out.push_back(b);
      }
    }
  }
}

bool inflate_deflate(const std::uint8_t* data, std::size_t size,
                     std::vector<std::uint8_t>& out, std::size_t max_out_bytes) {
  BitReader br{data, size, 0, 0, 0};
  bool ok = true;
  bool bfinal = false;
  while (!bfinal) {
    bfinal = br.read_bits(1, ok) != 0;
    std::uint32_t btype = br.read_bits(2, ok);
    if (!ok) return false;

    if (btype == 0) {
      std::uint8_t hdr[4]{};
      if (!br.read_bytes(hdr, 4)) return false;
      std::uint16_t len = static_cast<std::uint16_t>(hdr[0] | (hdr[1] << 8));
      std::uint16_t nlen = static_cast<std::uint16_t>(hdr[2] | (hdr[3] << 8));
      if (static_cast<std::uint16_t>(len ^ nlen) != 0xFFFFu) return false;
      if (out.size() + len > max_out_bytes) return false;
      std::size_t base = out.size();
      out.resize(base + len);
      if (!br.read_bytes(out.data() + base, len)) return false;
    } else if (btype == 1) {
      int ll[288]{};
      int dl[32]{};
      for (int i = 0; i <= 143; ++i) ll[i] = 8;
      for (int i = 144; i <= 255; ++i) ll[i] = 9;
      for (int i = 256; i <= 279; ++i) ll[i] = 7;
      for (int i = 280; i <= 287; ++i) ll[i] = 8;
      for (int i = 0; i < 32; ++i) dl[i] = 5;
      HuffTable litlen, dist;
      if (!litlen.build(ll, 288) || !dist.build(dl, 32)) return false;
      if (!decode_huff_codes(br, litlen, dist, out, max_out_bytes)) return false;
    } else if (btype == 2) {
      static constexpr int kOrder[19] = {
          16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      int hlit = static_cast<int>(br.read_bits(5, ok)) + 257;
      int hdist = static_cast<int>(br.read_bits(5, ok)) + 1;
      int hclen = static_cast<int>(br.read_bits(4, ok)) + 4;
      if (!ok || hlit > 286 || hdist > 30) return false;

      int cl[19]{};
      for (int i = 0; i < hclen; ++i) {
        cl[kOrder[i]] = static_cast<int>(br.read_bits(3, ok));
      }
      if (!ok) return false;
      HuffTable codelen;
      if (!codelen.build(cl, 19)) return false;

      std::vector<int> lengths(static_cast<std::size_t>(hlit + hdist), 0);
      int idx = 0;
      while (idx < hlit + hdist) {
        int sym = codelen.decode(br, ok);
        if (!ok || sym < 0) return false;
        if (sym < 16) {
          lengths[static_cast<std::size_t>(idx++)] = sym;
        } else {
          int repeat_val = 0;
          int repeat_cnt = 0;
          if (sym == 16) {
            if (idx == 0) return false;
            repeat_val = lengths[static_cast<std::size_t>(idx - 1)];
            repeat_cnt = 3 + static_cast<int>(br.read_bits(2, ok));
          } else if (sym == 17) {
            repeat_cnt = 3 + static_cast<int>(br.read_bits(3, ok));
          } else {
            repeat_cnt = 11 + static_cast<int>(br.read_bits(7, ok));
          }
          if (!ok || idx + repeat_cnt > hlit + hdist) return false;
          for (int r = 0; r < repeat_cnt; ++r) {
            lengths[static_cast<std::size_t>(idx++)] = repeat_val;
          }
        }
      }
      HuffTable litlen, dist;
      if (!litlen.build(lengths.data(), hlit) ||
          !dist.build(lengths.data() + hlit, hdist)) {
        return false;
      }
      if (!decode_huff_codes(br, litlen, dist, out, max_out_bytes)) return false;
    } else {
      return false;
    }
  }
  return true;
}

}  // namespace

std::size_t find_mpc_payload_offset(const std::vector<std::uint8_t>& bytes) {
  if (bytes.size() >= 8 && std::memcmp(bytes.data(), "ACVS", 4) == 0) {
    std::size_t scan = std::min<std::size_t>(bytes.size(), 256);
    for (std::size_t i = 4; i + 2 < scan; ++i) {
      if (bytes[i] == 0x1Fu && bytes[i + 1] == 0x8Bu && bytes[i + 2] == 0x08u) {
        return i;
      }
      if (bytes[i] == '{' || bytes[i] == '<') {
        return i;
      }
    }
  }
  return 0;
}

bool is_gzip_bytes(const std::vector<std::uint8_t>& bytes) {
  std::size_t off = find_mpc_payload_offset(bytes);
  return off + 3 <= bytes.size() &&
         bytes[off] == 0x1Fu && bytes[off + 1] == 0x8Bu && bytes[off + 2] == 0x08u;
}

bool try_inflate_gzip(const std::vector<std::uint8_t>& input,
                      std::vector<std::uint8_t>& out,
                      std::size_t max_out_bytes) {
  out.clear();
  std::size_t off = find_mpc_payload_offset(input);
  if (off + 18 > input.size()) return false;
  if (input[off] != 0x1Fu || input[off + 1] != 0x8Bu || input[off + 2] != 0x08u) {
    return false;
  }
  std::uint8_t flg = input[off + 3];
  std::size_t pos = off + 10;
  if (flg & 0x04u) {  // FEXTRA
    if (pos + 2 > input.size()) return false;
    std::uint16_t xlen = static_cast<std::uint16_t>(input[pos] | (input[pos + 1] << 8));
    pos += 2 + xlen;
  }
  if (flg & 0x08u) {  // FNAME
    while (pos < input.size() && input[pos] != 0) ++pos;
    if (pos >= input.size()) return false;
    ++pos;
  }
  if (flg & 0x10u) {  // FCOMMENT
    while (pos < input.size() && input[pos] != 0) ++pos;
    if (pos >= input.size()) return false;
    ++pos;
  }
  if (flg & 0x02u) {  // FHCRC
    pos += 2;
  }
  if (pos + 8 > input.size()) return false;
  return inflate_deflate(input.data() + pos, input.size() - pos - 8, out, max_out_bytes);
}

}  // namespace cratebridge
