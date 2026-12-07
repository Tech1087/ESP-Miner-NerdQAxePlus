#pragma once
// host shim: the firmware's mbedTLS SHA-256 calls on top of gbt::sha256
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <vector>
#include "gbt_core.h"
typedef struct { std::vector<unsigned char> *buf; } mbedtls_sha256_context;
static inline int mbedtls_sha256(const unsigned char *in, size_t n, unsigned char out[32], int is224) { (void) is224; gbt::sha256(in, n, out); return 0; }
static inline void mbedtls_sha256_init(mbedtls_sha256_context *c) { c->buf = new std::vector<unsigned char>(); }
static inline void mbedtls_sha256_free(mbedtls_sha256_context *c) { delete c->buf; c->buf = nullptr; }
static inline int mbedtls_sha256_starts(mbedtls_sha256_context *c, int is224) { (void) is224; c->buf->clear(); return 0; }
static inline int mbedtls_sha256_update(mbedtls_sha256_context *c, const unsigned char *in, size_t n) { c->buf->insert(c->buf->end(), in, in + n); return 0; }
static inline int mbedtls_sha256_finish(mbedtls_sha256_context *c, unsigned char out[32]) { gbt::sha256(c->buf->data(), c->buf->size(), out); return 0; }
