// Pulseforge Rewrite's stand-in for OpenSSL's SHA-256 in the GHX decoder (openssl.cpp, on the engine's src/sha256.cpp).
#pragma once
#include <cstddef>

#define SHA256_DIGEST_LENGTH 32
#define SHA256 ghx_sha256_oneshot

unsigned char* ghx_sha256_oneshot(const unsigned char* data, std::size_t n, unsigned char* digest);
