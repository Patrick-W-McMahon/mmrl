/* Hashes and ciphers for Chromium cookie stores; see crypto.hpp. */
#include "crypto.hpp"

#include <array>
#include <cstdint>
#include <cstring>

#include "aes.hpp"

namespace mmrl {

namespace {

std::uint32_t rotl(std::uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

}  // namespace

std::string sha1(std::string_view data) {
    std::uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::string msg(data);
    const std::uint64_t bits = static_cast<std::uint64_t>(data.size()) * 8;
    msg += '\x80';
    while (msg.size() % 64 != 56) msg += '\0';
    for (int i = 7; i >= 0; --i) msg += static_cast<char>((bits >> (8 * i)) & 0xff);
    for (std::size_t off = 0; off < msg.size(); off += 64) {
        std::uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            const auto *p = reinterpret_cast<const unsigned char *>(msg.data() + off + 4 * i);
            w[i] = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
        }
        for (int i = 16; i < 80; ++i) w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f, k;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const std::uint32_t t = rotl(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    std::string out;
    for (std::uint32_t v : h) {
        for (int i = 3; i >= 0; --i) out += static_cast<char>((v >> (8 * i)) & 0xff);
    }
    return out;
}

std::string hmac_sha1(std::string_view key, std::string_view data) {
    std::string k = key.size() > 64 ? sha1(key) : std::string(key);
    k.resize(64, '\0');
    std::string inner(64, '\0'), outer(64, '\0');
    for (int i = 0; i < 64; ++i) {
        inner[i] = static_cast<char>(k[i] ^ 0x36);
        outer[i] = static_cast<char>(k[i] ^ 0x5c);
    }
    inner.append(data.data(), data.size());
    return sha1(outer + sha1(inner));
}

std::string pbkdf2_hmac_sha1(std::string_view password, std::string_view salt, unsigned iterations, std::size_t length) {
    if (iterations < 1) throw std::invalid_argument("iteration value must be greater than 0.");
    std::string out;
    for (std::uint32_t block = 1; out.size() < length; ++block) {
        std::string s(salt);
        for (int i = 3; i >= 0; --i) s += static_cast<char>((block >> (8 * i)) & 0xff);
        std::string u = hmac_sha1(password, s);
        std::string t = u;
        for (unsigned it = 1; it < iterations; ++it) {
            u = hmac_sha1(password, u);
            for (std::size_t i = 0; i < t.size(); ++i) t[i] = static_cast<char>(t[i] ^ u[i]);
        }
        out += t;
    }
    out.resize(length);
    return out;
}

namespace {

using Block = std::array<std::uint8_t, 16>;

/* Multiplication in GF(2^128) as GCM defines it (NIST SP 800-38D, algorithm 1). */
Block gf_mult(const Block &x, const Block &y) {
    Block z{}, v = y;
    for (int i = 0; i < 128; ++i) {
        if (x[i / 8] & (0x80 >> (i % 8))) {
            for (int j = 0; j < 16; ++j) z[j] ^= v[j];
        }
        const bool lsb = v[15] & 1;
        for (int j = 15; j > 0; --j) v[j] = static_cast<std::uint8_t>((v[j] >> 1) | (v[j - 1] << 7));
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xe1;
    }
    return z;
}

/* GHASH over data padded with zeros to whole blocks. */
void ghash_update(Block &y, const Block &h, std::string_view data) {
    for (std::size_t off = 0; off < data.size(); off += 16) {
        for (std::size_t i = 0; i < 16 && off + i < data.size(); ++i) y[i] ^= static_cast<std::uint8_t>(data[off + i]);
        y = gf_mult(y, h);
    }
}

void ghash_lengths(Block &y, const Block &h, std::uint64_t aad_bits, std::uint64_t data_bits) {
    std::string lens;
    for (int i = 7; i >= 0; --i) lens += static_cast<char>((aad_bits >> (8 * i)) & 0xff);
    for (int i = 7; i >= 0; --i) lens += static_cast<char>((data_bits >> (8 * i)) & 0xff);
    ghash_update(y, h, lens);
}

Block encrypt(const Block &in, std::string_view key) {
    Block out;
    aes_encrypt_block(in.data(), out.data(), key);
    return out;
}

void inc32(Block &b) {
    for (int i = 15; i >= 12; --i) {
        if (++b[i] != 0) break;
    }
}

struct GcmState {
    Block h, j0;
};

GcmState gcm_start(std::string_view key, std::string_view nonce) {
    if (key.size() != 16 && key.size() != 24 && key.size() != 32) throw std::invalid_argument("bad AES key size");
    if (nonce.empty()) throw std::invalid_argument("empty GCM nonce");
    GcmState s;
    s.h = encrypt(Block{}, key);
    if (nonce.size() == 12) {
        s.j0 = Block{};
        std::memcpy(s.j0.data(), nonce.data(), 12);
        s.j0[15] = 1;
    } else {
        Block y{};
        ghash_update(y, s.h, nonce);
        ghash_lengths(y, s.h, 0, static_cast<std::uint64_t>(nonce.size()) * 8);
        s.j0 = y;
    }
    return s;
}

std::string gcm_ctr(const GcmState &s, std::string_view data, std::string_view key) {
    std::string out(data);
    Block counter = s.j0;
    for (std::size_t off = 0; off < out.size(); off += 16) {
        inc32(counter);
        const Block ks = encrypt(counter, key);
        for (std::size_t i = 0; i < 16 && off + i < out.size(); ++i) out[off + i] = static_cast<char>(out[off + i] ^ ks[i]);
    }
    return out;
}

std::string gcm_tag(const GcmState &s, std::string_view ciphertext, std::string_view key) {
    Block y{};
    ghash_update(y, s.h, ciphertext);
    ghash_lengths(y, s.h, 0, static_cast<std::uint64_t>(ciphertext.size()) * 8);
    const Block e = encrypt(s.j0, key);
    std::string tag(16, '\0');
    for (int i = 0; i < 16; ++i) tag[i] = static_cast<char>(y[i] ^ e[i]);
    return tag;
}

}  // namespace

std::optional<std::string> aes_gcm_decrypt_and_verify(std::string_view data, std::string_view key, std::string_view tag,
                                                      std::string_view nonce) {
    const GcmState s = gcm_start(key, nonce);
    const std::string want = gcm_tag(s, data, key);
    if (tag.size() != want.size()) return std::nullopt;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < want.size(); ++i) diff |= static_cast<unsigned char>(want[i] ^ tag[i]);
    if (diff) return std::nullopt;
    return gcm_ctr(s, data, key);
}

std::string aes_gcm_encrypt(std::string_view data, std::string_view key, std::string_view nonce, std::string *tag) {
    const GcmState s = gcm_start(key, nonce);
    std::string out = gcm_ctr(s, data, key);
    if (tag) *tag = gcm_tag(s, out, key);
    return out;
}

std::string python_b64decode(std::string_view text) {
    /* binascii.a2b_base64 in its non-strict mode. */
    for (unsigned char c : text) {
        if (c >= 0x80) throw std::invalid_argument("string argument should contain only ASCII characters");
    }
    auto value = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    /* As Python 3.13 reads it: '=' never ends the data; it only counts as padding after the last data character. */
    std::string out;
    int quad_pos = 0, pads = 0;
    unsigned left = 0;
    std::size_t data_chars = 0;
    for (unsigned char c : text) {
        if (c == '=') {
            ++pads;
            continue;
        }
        const int v = value(c);
        if (v < 0) continue;
        ++data_chars;
        pads = 0;
        switch (quad_pos) {
        case 0:
            left = static_cast<unsigned>(v);
            quad_pos = 1;
            break;
        case 1:
            out += static_cast<char>((left << 2) | (static_cast<unsigned>(v) >> 4));
            left = static_cast<unsigned>(v) & 0x0f;
            quad_pos = 2;
            break;
        case 2:
            out += static_cast<char>((left << 4) | (static_cast<unsigned>(v) >> 2));
            left = static_cast<unsigned>(v) & 0x03;
            quad_pos = 3;
            break;
        default:
            out += static_cast<char>((left << 6) | static_cast<unsigned>(v));
            left = 0;
            quad_pos = 0;
            break;
        }
    }
    if (quad_pos == 1)
        throw Base64Error("Invalid base64-encoded string: number of data characters (" + std::to_string(data_chars) +
                          ") cannot be 1 more than a multiple of 4");
    if (quad_pos != 0 && quad_pos + pads < 4) throw Base64Error("Incorrect padding");
    return out;
}

}  // namespace mmrl
