/* SHA-256 (FIPS 180-4) for the versus manifest and the lobby: see port_sha256.h. */
#include "port_sha256.h"

#include <string.h>

static const uint32_t k_round[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void block_c(uint32_t h[8], const uint8_t* p)
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, k;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) | ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);

        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (i = 0; i < 64; i++) {
        uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + k_round[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));

        k = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += k;
}

/* ---- the x86-64 SHA extensions (SHA-NI: AMD Zen and later, Intel Goldmont / Ice Lake and later) ------------------------------------
 * About seven times the portable code: the whole-disc line of the versus manifest hashes 1.4 GB. The round structure is the usual one
 * of Intel's reference (public domain sample by Jeffrey Walton): four rounds per step, the message schedule kept in four registers.
 * Chosen at run time from CPUID; the self test compares it with the portable code (port_sha256_force_portable). */
#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__clang__) || defined(__GNUC__))
#define HAVE_SHANI 1
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif

__attribute__((target("sha,sse4.1,ssse3"))) static void blocks_shani(uint32_t h[8], const uint8_t* p, size_t n)
{
    const __m128i mask = _mm_set_epi64x(0x0c0d0e0f08090a0bULL, 0x0405060700010203ULL);
    __m128i s0, s1, tmp, m[4];

    tmp = _mm_loadu_si128((const __m128i*)&h[0]);
    s1 = _mm_loadu_si128((const __m128i*)&h[4]);
    tmp = _mm_shuffle_epi32(tmp, 0xB1);     /* CDAB */
    s1 = _mm_shuffle_epi32(s1, 0x1B);       /* EFGH */
    s0 = _mm_alignr_epi8(tmp, s1, 8);       /* ABEF */
    s1 = _mm_blend_epi16(s1, tmp, 0xF0);    /* CDGH */
    for (; n > 0; n--, p += 64) {
        const __m128i abef = s0, cdgh = s1;
        int i;

        for (i = 0; i < 4; i++) {
            m[i] = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(p + 16 * i)), mask);
        }
        for (i = 0; i < 16; i++) {
            __m128i w = _mm_add_epi32(m[i & 3], _mm_loadu_si128((const __m128i*)&k_round[4 * i]));

            s1 = _mm_sha256rnds2_epu32(s1, s0, w);
            if (i >= 3 && i < 15) {
                m[(i + 1) & 3] = _mm_add_epi32(m[(i + 1) & 3], _mm_alignr_epi8(m[i & 3], m[(i - 1) & 3], 4));
                m[(i + 1) & 3] = _mm_sha256msg2_epu32(m[(i + 1) & 3], m[i & 3]);
            }
            s0 = _mm_sha256rnds2_epu32(s0, s1, _mm_shuffle_epi32(w, 0x0E));
            if (i >= 1 && i < 13) {
                m[(i - 1) & 3] = _mm_sha256msg1_epu32(m[(i - 1) & 3], m[i & 3]);
            }
        }
        s0 = _mm_add_epi32(s0, abef);
        s1 = _mm_add_epi32(s1, cdgh);
    }
    tmp = _mm_shuffle_epi32(s0, 0x1B);      /* FEBA */
    s1 = _mm_shuffle_epi32(s1, 0xB1);       /* DCHG */
    s0 = _mm_blend_epi16(tmp, s1, 0xF0);    /* DCBA */
    s1 = _mm_alignr_epi8(s1, tmp, 8);       /* HGFE */
    _mm_storeu_si128((__m128i*)&h[0], s0);
    _mm_storeu_si128((__m128i*)&h[4], s1);
}

static int cpu_has_shani(void)
{
    unsigned b7, c1;
#if defined(_MSC_VER)
    int r[4];

    __cpuid(r, 0);
    if (r[0] < 7) {
        return 0;
    }
    __cpuid(r, 1);
    c1 = (unsigned)r[2];
    __cpuidex(r, 7, 0);
    b7 = (unsigned)r[1];
#else
    unsigned a, b, c, d;

    if (__get_cpuid_max(0, NULL) < 7) {
        return 0;
    }
    __get_cpuid(1, &a, &b, &c, &d);
    c1 = c;
    __get_cpuid_count(7, 0, &a, &b, &c, &d);
    b7 = b;
#endif
    return (b7 >> 29 & 1) && (c1 >> 19 & 1) && (c1 >> 9 & 1); /* SHA, SSE4.1, SSSE3 */
}
#endif

static int g_accel = -1; /* -1 not decided, 0 portable, 1 SHA-NI */
static int g_force_portable;

static void blocks(uint32_t h[8], const uint8_t* p, size_t n)
{
#ifdef HAVE_SHANI
    if (g_accel < 0) {
        g_accel = cpu_has_shani();
    }
    if (g_accel && !g_force_portable) {
        blocks_shani(h, p, n);
        return;
    }
#endif
    for (; n > 0; n--, p += 64) {
        block_c(h, p);
    }
}

static void block(uint32_t h[8], const uint8_t* p)
{
    blocks(h, p, 1);
}

int port_sha256_accelerated(void)
{
#ifdef HAVE_SHANI
    if (g_accel < 0) {
        g_accel = cpu_has_shani();
    }
    return g_accel && !g_force_portable;
#else
    return 0;
#endif
}

void port_sha256_force_portable(int on)
{
    g_force_portable = on != 0;
}

void port_sha256_init(PortSha256* c)
{
    static const uint32_t iv[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };

    memcpy(c->h, iv, sizeof(iv));
    c->total = 0;
    c->used = 0;
}

void port_sha256_update(PortSha256* c, const void* data, size_t n)
{
    const uint8_t* p = (const uint8_t*)data;

    c->total += n;
    if (c->used > 0) {
        size_t take = 64 - c->used < n ? 64 - c->used : n;

        memcpy(c->buf + c->used, p, take);
        c->used += take;
        p += take;
        n -= take;
        if (c->used < 64) {
            return;
        }
        block(c->h, c->buf);
        c->used = 0;
    }
    if (n >= 64) {
        blocks(c->h, p, n / 64);
        p += n / 64 * 64;
        n %= 64;
    }
    memcpy(c->buf, p, n);
    c->used = n;
}

void port_sha256_final(PortSha256* c, uint8_t out[PORT_SHA256_SIZE])
{
    uint64_t bits = c->total * 8;
    int i;

    c->buf[c->used++] = 0x80;
    if (c->used > 56) {
        memset(c->buf + c->used, 0, 64 - c->used);
        block(c->h, c->buf);
        c->used = 0;
    }
    memset(c->buf + c->used, 0, 56 - c->used);
    for (i = 0; i < 8; i++) {
        c->buf[56 + i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    block(c->h, c->buf);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(c->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)c->h[i];
    }
}

void port_sha256_to_hex(const uint8_t digest[PORT_SHA256_SIZE], char out[PORT_SHA256_HEX])
{
    static const char hexd[] = "0123456789abcdef";
    int i;

    for (i = 0; i < PORT_SHA256_SIZE; i++) {
        out[i * 2] = hexd[digest[i] >> 4];
        out[i * 2 + 1] = hexd[digest[i] & 15];
    }
    out[64] = '\0';
}

static int hexval(char ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

int port_sha256_from_hex(const char* hex, uint8_t out[PORT_SHA256_SIZE])
{
    int i;

    for (i = 0; i < PORT_SHA256_SIZE; i++) {
        int hi = hexval(hex[i * 2]);
        int lo = hi < 0 ? -1 : hexval(hex[i * 2 + 1]);

        if (hi < 0 || lo < 0) {
            return 0;
        }
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return hex[64] == '\0';
}

void port_sha256_final_hex(PortSha256* c, char out[PORT_SHA256_HEX])
{
    uint8_t d[PORT_SHA256_SIZE];

    port_sha256_final(c, d);
    port_sha256_to_hex(d, out);
}

void port_sha256(const void* data, size_t n, uint8_t out[PORT_SHA256_SIZE])
{
    PortSha256 c;

    port_sha256_init(&c);
    port_sha256_update(&c, data, n);
    port_sha256_final(&c, out);
}

void port_sha256_hex(const void* data, size_t n, char out[PORT_SHA256_HEX])
{
    PortSha256 c;

    port_sha256_init(&c);
    port_sha256_update(&c, data, n);
    port_sha256_final_hex(&c, out);
}
