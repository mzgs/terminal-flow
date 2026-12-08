#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "aead_gcm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <bcrypt.h>
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#  include <stdlib.h>
#else
#  include <errno.h>
#  include <fcntl.h>
#  include <unistd.h>
#endif

static uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void store_be64(uint8_t *p, uint64_t v) {
    store_be32(p, (uint32_t)(v >> 32));
    store_be32(p + 4, (uint32_t)v);
}

static uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static void secure_zero(void *p, size_t n) {
    volatile uint8_t *vp = (volatile uint8_t *)p;
    while (n--) *vp++ = 0;
}

/* ------------------------------------------------------------------------ */
/* SHA-256 (FIPS 180-4)                                                     */
/* ------------------------------------------------------------------------ */

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static void sha256_block(uint32_t s[8], const uint8_t blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = load_be32(blk + i * 4);
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
    uint32_t e = s[4], f = s[5], g = s[6], h = s[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
    s[4] += e; s[5] += f; s[6] += g; s[7] += h;
}

void tf_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    uint32_t s[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    size_t off = 0;
    while (off + 64 <= len) {
        sha256_block(s, data + off);
        off += 64;
    }
    uint8_t tail[128];
    memset(tail, 0, sizeof tail);
    size_t rem = len - off;
    if (rem > 0 && data) memcpy(tail, data + off, rem);
    tail[rem] = 0x80u;
    size_t padded = (rem + 1 + 8 <= 64) ? 64 : 128;
    store_be64(tail + padded - 8, (uint64_t)len * 8u);
    sha256_block(s, tail);
    if (padded == 128) sha256_block(s, tail + 64);
    for (int i = 0; i < 8; ++i) store_be32(out + i * 4, s[i]);
}

/* ------------------------------------------------------------------------ */
/* AES-256 (FIPS 197) + GHASH / GCM (NIST SP 800-38D)                       */
/* ------------------------------------------------------------------------ */

static const uint8_t AES_SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static uint8_t xtime(uint8_t x) {
    return (uint8_t)((x << 1) ^ ((x & 0x80u) ? 0x1bu : 0x00u));
}

static void aes256_expand_key(const uint8_t key[32], uint8_t rk[240]) {
    memcpy(rk, key, 32);
    uint8_t rcon = 0x01u;
    for (int i = 32; i < 240; i += 4) {
        uint8_t t[4] = { rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1] };
        if (i % 32 == 0) {
            uint8_t tmp = t[0];
            t[0] = AES_SBOX[t[1]] ^ rcon;
            t[1] = AES_SBOX[t[2]];
            t[2] = AES_SBOX[t[3]];
            t[3] = AES_SBOX[tmp];
            rcon = xtime(rcon);
        } else if (i % 32 == 16) {
            t[0] = AES_SBOX[t[0]];
            t[1] = AES_SBOX[t[1]];
            t[2] = AES_SBOX[t[2]];
            t[3] = AES_SBOX[t[3]];
        }
        rk[i + 0] = rk[i - 32 + 0] ^ t[0];
        rk[i + 1] = rk[i - 32 + 1] ^ t[1];
        rk[i + 2] = rk[i - 32 + 2] ^ t[2];
        rk[i + 3] = rk[i - 32 + 3] ^ t[3];
    }
}

static void aes256_encrypt_block(const uint8_t rk[240], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; ++i) s[i] = in[i] ^ rk[i];
    for (int r = 1; r <= 14; ++r) {
        for (int i = 0; i < 16; ++i) s[i] = AES_SBOX[s[i]];
        /* ShiftRows */
        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t;
        t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        if (r < 14) {
            /* MixColumns */
            for (int c = 0; c < 4; ++c) {
                int o = c * 4;
                uint8_t a0 = s[o], a1 = s[o + 1], a2 = s[o + 2], a3 = s[o + 3];
                uint8_t xr = a0 ^ a1 ^ a2 ^ a3;
                s[o + 0] ^= xr ^ xtime(a0 ^ a1);
                s[o + 1] ^= xr ^ xtime(a1 ^ a2);
                s[o + 2] ^= xr ^ xtime(a2 ^ a3);
                s[o + 3] ^= xr ^ xtime(a3 ^ a0);
            }
        }
        const uint8_t *k = rk + r * 16;
        for (int i = 0; i < 16; ++i) s[i] ^= k[i];
    }
    memcpy(out, s, 16);
}

static void gf128_mul(const uint8_t x[16], const uint8_t y[16], uint8_t out[16]) {
    uint8_t z[16];
    uint8_t v[16];
    memset(z, 0, sizeof z);
    memcpy(v, y, sizeof v);
    for (int i = 0; i < 16; ++i) {
        for (int bit = 7; bit >= 0; --bit) {
            uint8_t mask = (uint8_t)(0u - ((x[i] >> bit) & 1u));
            for (int j = 0; j < 16; ++j) z[j] ^= (uint8_t)(v[j] & mask);
            uint8_t lsb = (uint8_t)(v[15] & 1u);
            for (int j = 15; j > 0; --j) v[j] = (uint8_t)((v[j] >> 1) | (v[j - 1] << 7));
            v[0] >>= 1;
            v[0] ^= (uint8_t)(0xe1u & (0u - lsb));
        }
    }
    memcpy(out, z, 16);
}

static void ghash_update(uint8_t y[16], const uint8_t h[16], const uint8_t *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t chunk = (len - off >= 16) ? 16 : (len - off);
        for (size_t i = 0; i < chunk; ++i) y[i] ^= data[off + i];
        gf128_mul(y, h, y);
        off += chunk;
    }
}

static void gcm_gctr(const uint8_t rk[240], const uint8_t icb[16],
                     const uint8_t *in, size_t len, uint8_t *out) {
    uint8_t cb[16], ks[16];
    memcpy(cb, icb, 16);
    size_t off = 0;
    while (off < len) {
        aes256_encrypt_block(rk, cb, ks);
        size_t chunk = (len - off >= 16) ? 16 : (len - off);
        for (size_t i = 0; i < chunk; ++i) out[off + i] = in[off + i] ^ ks[i];
        store_be32(cb + 12, load_be32(cb + 12) + 1u);
        off += chunk;
    }
    secure_zero(ks, sizeof ks);
}

static void gcm_compute_tag(const uint8_t rk[240], const uint8_t j0[16],
                            const uint8_t *aad, size_t aad_len,
                            const uint8_t *ct, size_t ct_len,
                            uint8_t tag[16]) {
    uint8_t h[16], s[16], lengths[16], ej0[16];
    memset(h, 0, sizeof h);
    memset(s, 0, sizeof s);
    aes256_encrypt_block(rk, h, h);
    if (aad_len > 0) ghash_update(s, h, aad, aad_len);
    if (ct_len > 0) ghash_update(s, h, ct, ct_len);
    store_be64(lengths, (uint64_t)aad_len * 8u);
    store_be64(lengths + 8, (uint64_t)ct_len * 8u);
    ghash_update(s, h, lengths, 16);
    aes256_encrypt_block(rk, j0, ej0);
    for (int i = 0; i < 16; ++i) tag[i] = s[i] ^ ej0[i];
    secure_zero(h, sizeof h);
    secure_zero(ej0, sizeof ej0);
}

bool tf_aes256_gcm_encrypt(const uint8_t key[32], const uint8_t nonce[12],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *pt, size_t pt_len,
                           uint8_t *ct, uint8_t tag[16]) {
    if (!key || !nonce || !tag) return false;
    if ((aad_len > 0 && !aad) || (pt_len > 0 && (!pt || !ct))) return false;
    uint8_t rk[240];
    aes256_expand_key(key, rk);
    uint8_t j0[16], icb[16];
    memcpy(j0, nonce, 12);
    store_be32(j0 + 12, 1u);
    memcpy(icb, j0, 16);
    store_be32(icb + 12, 2u);
    if (pt_len > 0) gcm_gctr(rk, icb, pt, pt_len, ct);
    gcm_compute_tag(rk, j0, aad, aad_len, ct, pt_len, tag);
    secure_zero(rk, sizeof rk);
    return true;
}

bool tf_aes256_gcm_decrypt(const uint8_t key[32], const uint8_t nonce[12],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *ct, size_t ct_len,
                           const uint8_t tag[16], uint8_t *pt) {
    if (!key || !nonce || !tag) return false;
    if ((aad_len > 0 && !aad) || (ct_len > 0 && (!ct || !pt))) return false;
    uint8_t rk[240];
    aes256_expand_key(key, rk);
    uint8_t j0[16], icb[16], expected[16];
    memcpy(j0, nonce, 12);
    store_be32(j0 + 12, 1u);
    gcm_compute_tag(rk, j0, aad, aad_len, ct, ct_len, expected);
    uint8_t diff = 0;
    for (int i = 0; i < 16; ++i) diff |= (uint8_t)(expected[i] ^ tag[i]);
    secure_zero(expected, sizeof expected);
    if (diff != 0) {
        secure_zero(rk, sizeof rk);
        if (pt && ct_len > 0) secure_zero(pt, ct_len);
        return false;
    }
    memcpy(icb, j0, 16);
    store_be32(icb + 12, 2u);
    if (ct_len > 0) gcm_gctr(rk, icb, ct, ct_len, pt);
    secure_zero(rk, sizeof rk);
    return true;
}

/* ------------------------------------------------------------------------ */
/* OS Random Bytes                                                          */
/* ------------------------------------------------------------------------ */

bool tf_random_bytes(uint8_t *out, size_t len) {
    if (len == 0) return true;
    if (!out) return false;
#if defined(_WIN32)
    return BCryptGenRandom(NULL, out, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(out, len);
    return true;
#else
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, out + got, len - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) {
            close(fd);
            return false;
        }
        got += (size_t)n;
    }
    close(fd);
    return true;
#endif
}

/* ------------------------------------------------------------------------ */
/* Base64 (RFC 4648 standard)                                               */
/* ------------------------------------------------------------------------ */

static const char B64_ENC[65] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64_dec_char(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

size_t tf_base64_encoded_size(size_t in_len) {
    return ((in_len + 2u) / 3u) * 4u + 1u;
}

bool tf_base64_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap, size_t *out_len) {
    size_t need = tf_base64_encoded_size(in_len);
    if (!out || out_cap < need || (in_len > 0 && !in)) return false;
    size_t i = 0, o = 0;
    while (i + 3 <= in_len) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = B64_ENC[(v >> 18) & 63u];
        out[o++] = B64_ENC[(v >> 12) & 63u];
        out[o++] = B64_ENC[(v >> 6) & 63u];
        out[o++] = B64_ENC[v & 63u];
        i += 3;
    }
    size_t rem = in_len - i;
    if (rem == 1) {
        uint32_t v = (uint32_t)in[i] << 16;
        out[o++] = B64_ENC[(v >> 18) & 63u];
        out[o++] = B64_ENC[(v >> 12) & 63u];
        out[o++] = '=';
        out[o++] = '=';
    } else if (rem == 2) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8);
        out[o++] = B64_ENC[(v >> 18) & 63u];
        out[o++] = B64_ENC[(v >> 12) & 63u];
        out[o++] = B64_ENC[(v >> 6) & 63u];
        out[o++] = '=';
    }
    out[o] = '\0';
    if (out_len) *out_len = o;
    return true;
}

bool tf_base64_decode(const char *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (!in || (in_len % 4u) != 0) return false;
    if (in_len == 0) {
        if (out_len) *out_len = 0;
        return true;
    }
    size_t pad = 0;
    if (in[in_len - 1] == '=') pad++;
    if (in[in_len - 2] == '=') pad++;
    size_t dec_len = (in_len / 4u) * 3u - pad;
    if (dec_len > out_cap || (dec_len > 0 && !out)) return false;

    size_t o = 0;
    for (size_t i = 0; i < in_len; i += 4) {
        int a = b64_dec_char((unsigned char)in[i]);
        int b = b64_dec_char((unsigned char)in[i + 1]);
        bool p2 = (in[i + 2] == '=');
        bool p3 = (in[i + 3] == '=');
        if (a < 0 || b < 0) return false;
        if ((p2 || p3) && i + 4 != in_len) return false;
        if (p2 && !p3) return false;
        int c = p2 ? 0 : b64_dec_char((unsigned char)in[i + 2]);
        int d = p3 ? 0 : b64_dec_char((unsigned char)in[i + 3]);
        if (c < 0 || d < 0) return false;
        /* Reject non-canonical trailing bits */
        if (p2 && (b & 0x0f) != 0) return false;
        if (!p2 && p3 && (c & 0x03) != 0) return false;

        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        out[o++] = (uint8_t)(v >> 16);
        if (!p2) out[o++] = (uint8_t)(v >> 8);
        if (!p3) out[o++] = (uint8_t)v;
    }
    if (out_len) *out_len = o;
    return true;
}

/* ------------------------------------------------------------------------ */
/* UUID v4                                                                  */
/* ------------------------------------------------------------------------ */

bool tf_uuid_v4(char out[37]) {
    if (!out) return false;
    uint8_t b[16];
    if (!tf_random_bytes(b, sizeof b)) return false;
    b[6] = (uint8_t)((b[6] & 0x0fu) | 0x40u); /* version 4 */
    b[8] = (uint8_t)((b[8] & 0x3fu) | 0x80u); /* RFC 4122 variant */
    snprintf(out, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return true;
}

static bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool tf_uuid_valid(const char *s) {
    if (!s || strlen(s) != 36) return false;
    for (int i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else {
            if (!is_hex_digit(s[i])) return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* Rust-compatible enc-v1 SSH secret codec                                  */
/* ------------------------------------------------------------------------ */

static void derive_app_key(uint8_t out[32]) {
    /* Matches Rust TerminalFlow storage.rs app_encryption_key() for backup compatibility. */
    static const char label[] = "RustTerminal SSH passwords v1 2026-10-05";
    tf_sha256((const uint8_t *)label, sizeof(label) - 1, out);
}

bool tf_secret_encrypt(const char *profile_id, const char *plaintext, char *out, size_t out_cap) {
    if (!profile_id || !*profile_id || !plaintext || !out || out_cap == 0) return false;
    size_t pt_len = strlen(plaintext);
    uint8_t key[32], nonce[12], tag[16];
    derive_app_key(key);
    if (!tf_random_bytes(nonce, sizeof nonce)) {
        secure_zero(key, sizeof key);
        return false;
    }

    uint8_t *ct = pt_len > 0 ? (uint8_t *)malloc(pt_len) : NULL;
    if (pt_len > 0 && !ct) {
        secure_zero(key, sizeof key);
        return false;
    }
    bool ok = tf_aes256_gcm_encrypt(key, nonce,
                                    (const uint8_t *)profile_id, strlen(profile_id),
                                    (const uint8_t *)plaintext, pt_len, ct, tag);
    secure_zero(key, sizeof key);
    if (!ok) {
        free(ct);
        return false;
    }

    char b64_nonce[24], b64_tag[32];
    size_t ct_b64_cap = tf_base64_encoded_size(pt_len);
    char *b64_ct = (char *)malloc(ct_b64_cap);
    ok = b64_ct &&
         tf_base64_encode(nonce, sizeof nonce, b64_nonce, sizeof b64_nonce, NULL) &&
         tf_base64_encode(tag, sizeof tag, b64_tag, sizeof b64_tag, NULL) &&
         tf_base64_encode(ct, pt_len, b64_ct, ct_b64_cap, NULL);
    free(ct);
    if (ok) {
        int n = snprintf(out, out_cap, "enc-v1:%s:%s:%s", b64_nonce, b64_tag, b64_ct);
        ok = (n > 0 && (size_t)n < out_cap);
    }
    free(b64_ct);
    return ok;
}

bool tf_secret_decrypt(const char *profile_id, const char *encoded, char *out, size_t out_cap) {
    if (!profile_id || !*profile_id || !encoded || !out || out_cap == 0) return false;
    if (strncmp(encoded, "enc-v1:", 7) != 0) return false;
    const char *p1 = encoded + 7;
    const char *c1 = strchr(p1, ':');
    if (!c1) return false;
    const char *p2 = c1 + 1;
    const char *c2 = strchr(p2, ':');
    if (!c2) return false;
    const char *p3 = c2 + 1;
    if (strchr(p3, ':') != NULL) return false;

    uint8_t nonce[16], tag[20];
    size_t nonce_len = 0, tag_len = 0;
    if (!tf_base64_decode(p1, (size_t)(c1 - p1), nonce, sizeof nonce, &nonce_len) || nonce_len != 12)
        return false;
    if (!tf_base64_decode(p2, (size_t)(c2 - p2), tag, sizeof tag, &tag_len) || tag_len != 16)
        return false;

    size_t p3_len = strlen(p3);
    size_t max_ct = (p3_len / 4u) * 3u + 1u;
    uint8_t *ct = (uint8_t *)malloc(max_ct);
    if (!ct) return false;
    size_t ct_len = 0;
    if (!tf_base64_decode(p3, p3_len, ct, max_ct, &ct_len)) {
        free(ct);
        return false;
    }
    if (ct_len + 1 > out_cap) {
        free(ct);
        return false;
    }

    uint8_t key[32];
    derive_app_key(key);
    bool ok = tf_aes256_gcm_decrypt(key, nonce,
                                    (const uint8_t *)profile_id, strlen(profile_id),
                                    ct, ct_len, tag, (uint8_t *)out);
    secure_zero(key, sizeof key);
    free(ct);
    if (!ok) {
        out[0] = '\0';
        return false;
    }
    if (memchr(out, '\0', ct_len) != NULL) {
        secure_zero(out, ct_len);
        return false;
    }
    out[ct_len] = '\0';
    return true;
}

bool tf_secret_decrypt_legacy(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *ct_and_tag, size_t len,
                              const char *profile_id, char *out, size_t out_cap) {
    if (!key || !nonce || !ct_and_tag || len < 16 || !profile_id || !*profile_id || !out || out_cap == 0)
        return false;
    size_t ct_len = len - 16;
    if (ct_len + 1 > out_cap) return false;
    bool ok = tf_aes256_gcm_decrypt(key, nonce,
                                    (const uint8_t *)profile_id, strlen(profile_id),
                                    ct_and_tag, ct_len, ct_and_tag + ct_len, (uint8_t *)out);
    if (!ok) {
        out[0] = '\0';
        return false;
    }
    if (memchr(out, '\0', ct_len) != NULL) {
        secure_zero(out, ct_len);
        return false;
    }
    out[ct_len] = '\0';
    return true;
}
