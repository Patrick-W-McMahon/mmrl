/*
 * AES-CBC decryption for HLS streams that use METHOD=AES-128 (a key the
 * playlist names, fetched over HTTP). This is the plain encryption the HLS
 * spec defines, not DRM: MMRL refuses SAMPLE-AES and every DRM key system.
 */
#ifndef MMRL_AES_HPP
#define MMRL_AES_HPP

#include <cstdint>
#include <string>
#include <string_view>

namespace mmrl {

/* Decrypts data (a multiple of 16 bytes) with a 16, 24 or 32 byte key and a 16 byte IV.
   Throws std::invalid_argument for bad sizes. */
std::string aes_cbc_decrypt(std::string_view data, std::string_view key, std::string_view iv);

/* yt-dlp's unpad_pkcs7: drops as many bytes as the last byte says. Throws std::invalid_argument if data is empty. */
std::string unpad_pkcs7(std::string data);

/* Encrypts one block (for tests). */
void aes_encrypt_block(const std::uint8_t in[16], std::uint8_t out[16], std::string_view key);

}  // namespace mmrl

#endif
