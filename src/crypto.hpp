/*
 * Hashes and ciphers for reading a Chromium browser's own cookie store (see
 * browser.cpp): SHA-1, HMAC-SHA1, PBKDF2-HMAC-SHA1, AES-GCM and base64 as
 * Python's base64.b64decode reads it. Chromium encrypts the cookies it keeps
 * on disk with a key the user's own system keeps for them; this is not DRM.
 */
#ifndef MMRL_CRYPTO_HPP
#define MMRL_CRYPTO_HPP

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace mmrl {

/* The 20-byte SHA-1 digest. */
std::string sha1(std::string_view data);

/* HMAC with SHA-1 (RFC 2104). */
std::string hmac_sha1(std::string_view key, std::string_view data);

/* hashlib.pbkdf2_hmac('sha1', password, salt, iterations, length). */
std::string pbkdf2_hmac_sha1(std::string_view password, std::string_view salt, unsigned iterations, std::size_t length);

/* AES-GCM with no associated data: the plaintext, or nothing when the 16-byte tag does not match.
   The key is 16, 24 or 32 bytes (std::invalid_argument otherwise); the nonce any length but empty. */
std::optional<std::string> aes_gcm_decrypt_and_verify(std::string_view data, std::string_view key, std::string_view tag,
                                                      std::string_view nonce);

/* The matching encryption, for tests: the ciphertext, and the tag in *tag. */
std::string aes_gcm_encrypt(std::string_view data, std::string_view key, std::string_view nonce, std::string *tag);

/* binascii.Error, with Python's message. */
struct Base64Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/* base64.b64decode(text) with validate=False: characters outside the alphabet are skipped. */
std::string python_b64decode(std::string_view text);

}  // namespace mmrl

#endif
