#ifndef DEATHBOOBS_INTERNAL_OPERATION_FINGERPRINT_H
#define DEATHBOOBS_INTERNAL_OPERATION_FINGERPRINT_H

#include "bytes.h"
#include "page_codec.h"

typedef struct OperationFingerprint {
    u32 state[8];
    u64 length;
    usize used;
    u8 block[64];
} OperationFingerprint;

static inline u32 sha256_rotate(u32 value, u32 count) {
    return (value >> count) | (value << (32 - count));
}

static inline void operation_fingerprint_block(OperationFingerprint *hash) {
    static const u32 constants[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    u32 words[64];
    for (usize i = 0; i < 16; ++i) {
        const u8 *bytes = hash->block + i * 4;
        words[i] = ((u32)bytes[0] << 24) | ((u32)bytes[1] << 16) | ((u32)bytes[2] << 8) | bytes[3];
    }
    for (usize i = 16; i < 64; ++i) {
        u32 earlier = words[i - 15];
        u32 later = words[i - 2];
        u32 sigma0 = sha256_rotate(earlier, 7) ^ sha256_rotate(earlier, 18) ^ (earlier >> 3);
        u32 sigma1 = sha256_rotate(later, 17) ^ sha256_rotate(later, 19) ^ (later >> 10);
        words[i] = words[i - 16] + sigma0 + words[i - 7] + sigma1;
    }
    u32 a = hash->state[0], b = hash->state[1], c = hash->state[2], d = hash->state[3];
    u32 e = hash->state[4], f = hash->state[5], g = hash->state[6], h = hash->state[7];
    for (usize i = 0; i < 64; ++i) {
        u32 sum1 = sha256_rotate(e, 6) ^ sha256_rotate(e, 11) ^ sha256_rotate(e, 25);
        u32 choose = (e & f) ^ (~e & g);
        u32 combined = h + sum1 + choose + constants[i] + words[i];
        u32 sum0 = sha256_rotate(a, 2) ^ sha256_rotate(a, 13) ^ sha256_rotate(a, 22);
        u32 majority = (a & b) ^ (a & c) ^ (b & c);
        h = g;
        g = f;
        f = e;
        e = d + combined;
        d = c;
        c = b;
        b = a;
        a = combined + sum0 + majority;
    }
    hash->state[0] += a;
    hash->state[1] += b;
    hash->state[2] += c;
    hash->state[3] += d;
    hash->state[4] += e;
    hash->state[5] += f;
    hash->state[6] += g;
    hash->state[7] += h;
}

static inline void operation_fingerprint_init(OperationFingerprint *hash) {
    static const u32 initial[] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    };
    deathboobs_bytes_copy(hash->state, initial, sizeof(initial));
    hash->length = 0;
    hash->used = 0;
}

static inline void operation_fingerprint_bytes(OperationFingerprint *hash, const void *data, usize size) {
    const u8 *bytes = data;
    hash->length += size;
    for (usize i = 0; i < size; ++i) {
        hash->block[hash->used++] = bytes[i];
        if (hash->used == sizeof(hash->block)) {
            operation_fingerprint_block(hash);
            hash->used = 0;
        }
    }
}

static inline void operation_fingerprint_finish(OperationFingerprint *hash, u8 *out) {
    u64 bit_length = hash->length * 8;
    hash->block[hash->used++] = 0x80;
    if (hash->used > 56) {
        deathboobs_bytes_zero(hash->block + hash->used, sizeof(hash->block) - hash->used);
        operation_fingerprint_block(hash);
        hash->used = 0;
    }
    deathboobs_bytes_zero(hash->block + hash->used, 56 - hash->used);
    for (usize i = 0; i < 8; ++i) {
        hash->block[63 - i] = (u8)(bit_length >> (i * 8));
    }
    operation_fingerprint_block(hash);
    for (usize i = 0; i < 8; ++i) {
        u32 word = hash->state[i];
        out[i * 4] = (u8)(word >> 24);
        out[i * 4 + 1] = (u8)(word >> 16);
        out[i * 4 + 2] = (u8)(word >> 8);
        out[i * 4 + 3] = (u8)word;
    }
}

/* Numeric command arguments use little-endian, independently of SHA-256. */
static inline void operation_fingerprint_u64(OperationFingerprint *hash, u64 value) {
    u8 bytes[8];
    put_u64_le(bytes, value);
    operation_fingerprint_bytes(hash, bytes, sizeof(bytes));
}

static inline void operation_fingerprint_blob(OperationFingerprint *hash, const void *data, u32 size) {
    u8 bytes[4];
    put_u32_le(bytes, size);
    operation_fingerprint_bytes(hash, bytes, sizeof(bytes));
    operation_fingerprint_bytes(hash, data, size);
}

#endif
