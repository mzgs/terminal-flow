#ifndef TF_AEAD_GCM_H
#define TF_AEAD_GCM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* FIPS 180-4 SHA-256. */
void tf_sha256(const uint8_t *data, size_t len, uint8_t out[32]);

/* NIST SP 800-38D AES-256-GCM (96-bit nonce, 128-bit tag).
 * ct may alias pt. Returns false only on invalid NULL arguments when len > 0. */
bool tf_aes256_gcm_encrypt(const uint8_t key[32], const uint8_t nonce[12],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *pt, size_t pt_len,
                           uint8_t *ct, uint8_t tag[16]);

/* Verifies tag in constant time before returning true; wipes pt on auth failure. */
bool tf_aes256_gcm_decrypt(const uint8_t key[32], const uint8_t nonce[12],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *ct, size_t ct_len,
                           const uint8_t tag[16], uint8_t *pt);

/* Cryptographically secure random bytes from the OS. */
bool tf_random_bytes(uint8_t *out, size_t len);

/* Standard RFC 4648 Base64 with '=' padding. */
size_t tf_base64_encoded_size(size_t in_len);
bool tf_base64_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap, size_t *out_len);
bool tf_base64_decode(const char *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len);

/* Canonical lowercase UUID v4 generation & validation ("xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"). */
bool tf_uuid_v4(char out[37]);
bool tf_uuid_valid(const char *s);

/* Rust TerminalFlow compatible SSH secret codec ("enc-v1:<nonce>:<tag>:<ct>"). */
bool tf_secret_encrypt(const char *profile_id, const char *plaintext, char *out, size_t out_cap);
bool tf_secret_decrypt(const char *profile_id, const char *encoded, char *out, size_t out_cap);
bool tf_secret_decrypt_legacy(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *ct_and_tag, size_t len,
                              const char *profile_id, char *out, size_t out_cap);

#endif /* TF_AEAD_GCM_H */
