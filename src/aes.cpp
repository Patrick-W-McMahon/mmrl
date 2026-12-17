/*
 * AES (FIPS-197), written from the standard. Table-free S-box arithmetic is
 * not needed here; the tables below are the standard's.
 */
#include "aes.hpp"

#include <array>
#include <stdexcept>

namespace mmrl {
namespace {

using Block = std::array<std::uint8_t, 16>;

constexpr std::uint8_t kSbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9,
    0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f,
    0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15, 0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07,
    0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3,
    0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58,
    0xcf, 0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3,
    0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f,
    0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73, 0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88,
    0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac,
    0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a,
    0xae, 0x08, 0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70,
    0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11,
    0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf, 0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42,
    0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

std::uint8_t inv_sbox(std::uint8_t v) {
    static const std::array<std::uint8_t, 256> table = [] {
        std::array<std::uint8_t, 256> t{};
        for (int i = 0; i < 256; ++i) t[kSbox[i]] = static_cast<std::uint8_t>(i);
        return t;
    }();
    return table[v];
}

std::uint8_t xtime(std::uint8_t x) { return static_cast<std::uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }

std::uint8_t mul(std::uint8_t a, std::uint8_t b) {
    std::uint8_t r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return r;
}

struct KeySchedule {
    int rounds = 0;
    std::array<std::uint8_t, 240> w{};
};

KeySchedule expand_key(std::string_view key) {
    std::size_t nk = key.size() / 4;
    if (key.size() != 16 && key.size() != 24 && key.size() != 32) throw std::invalid_argument("AES keys are 16, 24 or 32 bytes");
    KeySchedule ks;
    ks.rounds = static_cast<int>(nk) + 6;
    std::size_t total = 4 * (static_cast<std::size_t>(ks.rounds) + 1);
    for (std::size_t i = 0; i < key.size(); ++i) ks.w[i] = static_cast<std::uint8_t>(key[i]);
    std::uint8_t rcon = 1;
    for (std::size_t i = nk; i < total; ++i) {
        std::uint8_t t[4] = {ks.w[4 * (i - 1)], ks.w[4 * (i - 1) + 1], ks.w[4 * (i - 1) + 2], ks.w[4 * (i - 1) + 3]};
        if (i % nk == 0) {
            std::uint8_t first = t[0];
            t[0] = static_cast<std::uint8_t>(kSbox[t[1]] ^ rcon);
            t[1] = kSbox[t[2]];
            t[2] = kSbox[t[3]];
            t[3] = kSbox[first];
            rcon = xtime(rcon);
        } else if (nk > 6 && i % nk == 4) {
            for (std::uint8_t &b : t) b = kSbox[b];
        }
        for (int j = 0; j < 4; ++j) ks.w[4 * i + j] = static_cast<std::uint8_t>(ks.w[4 * (i - nk) + j] ^ t[j]);
    }
    return ks;
}

void add_round_key(Block &s, const KeySchedule &ks, int round) {
    for (int i = 0; i < 16; ++i) s[i] ^= ks.w[16 * round + i];
}

void decrypt_block(Block &s, const KeySchedule &ks) {
    add_round_key(s, ks, ks.rounds);
    for (int round = ks.rounds - 1; round >= 0; --round) {
        /* Inverse shift rows (state is column-major: s[row + 4 * col]). */
        Block t = s;
        for (int r = 1; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) s[r + 4 * ((c + r) % 4)] = t[r + 4 * c];
        }
        for (std::uint8_t &b : s) b = inv_sbox(b);
        add_round_key(s, ks, round);
        if (round == 0) break;
        for (int c = 0; c < 4; ++c) {
            std::uint8_t a0 = s[4 * c], a1 = s[4 * c + 1], a2 = s[4 * c + 2], a3 = s[4 * c + 3];
            s[4 * c] = static_cast<std::uint8_t>(mul(a0, 14) ^ mul(a1, 11) ^ mul(a2, 13) ^ mul(a3, 9));
            s[4 * c + 1] = static_cast<std::uint8_t>(mul(a0, 9) ^ mul(a1, 14) ^ mul(a2, 11) ^ mul(a3, 13));
            s[4 * c + 2] = static_cast<std::uint8_t>(mul(a0, 13) ^ mul(a1, 9) ^ mul(a2, 14) ^ mul(a3, 11));
            s[4 * c + 3] = static_cast<std::uint8_t>(mul(a0, 11) ^ mul(a1, 13) ^ mul(a2, 9) ^ mul(a3, 14));
        }
    }
}

void encrypt_block_impl(Block &s, const KeySchedule &ks) {
    add_round_key(s, ks, 0);
    for (int round = 1; round <= ks.rounds; ++round) {
        for (std::uint8_t &b : s) b = kSbox[b];
        Block t = s;
        for (int r = 1; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) s[r + 4 * c] = t[r + 4 * ((c + r) % 4)];
        }
        if (round != ks.rounds) {
            for (int c = 0; c < 4; ++c) {
                std::uint8_t a0 = s[4 * c], a1 = s[4 * c + 1], a2 = s[4 * c + 2], a3 = s[4 * c + 3];
                s[4 * c] = static_cast<std::uint8_t>(mul(a0, 2) ^ mul(a1, 3) ^ a2 ^ a3);
                s[4 * c + 1] = static_cast<std::uint8_t>(a0 ^ mul(a1, 2) ^ mul(a2, 3) ^ a3);
                s[4 * c + 2] = static_cast<std::uint8_t>(a0 ^ a1 ^ mul(a2, 2) ^ mul(a3, 3));
                s[4 * c + 3] = static_cast<std::uint8_t>(mul(a0, 3) ^ a1 ^ a2 ^ mul(a3, 2));
            }
        }
        add_round_key(s, ks, round);
    }
}

}  // namespace

std::string aes_cbc_decrypt(std::string_view data, std::string_view key, std::string_view iv) {
    if (iv.size() != 16) throw std::invalid_argument("the AES IV must be 16 bytes");
    if (data.size() % 16 != 0) throw std::invalid_argument("AES-CBC data must be a multiple of 16 bytes");
    KeySchedule ks = expand_key(key);
    std::string out(data.size(), '\0');
    Block prev;
    for (int i = 0; i < 16; ++i) prev[i] = static_cast<std::uint8_t>(iv[i]);
    for (std::size_t off = 0; off < data.size(); off += 16) {
        Block s, cipher;
        for (int i = 0; i < 16; ++i) cipher[i] = s[i] = static_cast<std::uint8_t>(data[off + i]);
        decrypt_block(s, ks);
        for (int i = 0; i < 16; ++i) out[off + i] = static_cast<char>(s[i] ^ prev[i]);
        prev = cipher;
    }
    return out;
}

std::string unpad_pkcs7(std::string data) {
    if (data.empty()) throw std::invalid_argument("nothing to unpad");
    std::size_t pad = static_cast<unsigned char>(data.back());
    /* Python's data[:-n]: n == 0 gives an empty string; n past the length gives an empty string too. */
    if (pad == 0 || pad >= data.size()) return std::string();
    data.resize(data.size() - pad);
    return data;
}

void aes_encrypt_block(const std::uint8_t in[16], std::uint8_t out[16], std::string_view key) {
    KeySchedule ks = expand_key(key);
    Block s;
    for (int i = 0; i < 16; ++i) s[i] = in[i];
    encrypt_block_impl(s, ks);
    for (int i = 0; i < 16; ++i) out[i] = s[i];
}

}  // namespace mmrl
