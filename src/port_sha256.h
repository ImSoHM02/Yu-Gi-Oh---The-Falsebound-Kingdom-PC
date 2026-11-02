/*
 * SHA-256 (FIPS 180-4), written for the port (docs/multiplayer-plan.md, section 4: the owner chose SHA-256 for the versus manifest,
 * 2026-11-02). The manifest hashes the executable, the disc image and every mod file with it; the lobby's commit-reveal steps
 * (section 5) use the same calls. Checked against the NIST test vectors in the self test (port_selftest_manifest.c).
 *
 * Plain C, no dependencies.
 */
#ifndef PORT_SHA256_H
#define PORT_SHA256_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_SHA256_SIZE 32 /* bytes of a digest */
#define PORT_SHA256_HEX 65  /* 64 hex digits plus NUL */

typedef struct PortSha256 {
    uint32_t h[8];
    uint64_t total; /* bytes hashed so far */
    uint8_t buf[64];
    size_t used;
} PortSha256;

void port_sha256_init(PortSha256* c);
void port_sha256_update(PortSha256* c, const void* data, size_t n);
/* The digest; the context is spent afterwards (init it again to reuse it). */
void port_sha256_final(PortSha256* c, uint8_t out[PORT_SHA256_SIZE]);
void port_sha256_final_hex(PortSha256* c, char out[PORT_SHA256_HEX]);

/* One call. */
void port_sha256(const void* data, size_t n, uint8_t out[PORT_SHA256_SIZE]);
void port_sha256_hex(const void* data, size_t n, char out[PORT_SHA256_HEX]);

/* 1 when the x86-64 SHA extensions are used (chosen from CPUID at the first hash); the self test compares both paths by forcing
 * the portable code (not thread-safe: only while nothing else hashes). */
int port_sha256_accelerated(void);
void port_sha256_force_portable(int on);

/* A digest as 64 lower-case hex digits plus NUL, and back (0 when `hex` is not 64 hex digits). */
void port_sha256_to_hex(const uint8_t digest[PORT_SHA256_SIZE], char out[PORT_SHA256_HEX]);
int port_sha256_from_hex(const char* hex, uint8_t out[PORT_SHA256_SIZE]);

#ifdef __cplusplus
}
#endif

#endif
