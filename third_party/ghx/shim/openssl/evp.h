// Pulseforge Rewrite's stand-in for OpenSSL's EVP digests in GHX (its reader and writer):
// SHA-256 only (openssl.cpp, on the engine's src/sha256.cpp).
#pragma once
#include <cstddef>

#define EVP_MD_CTX ghx_evp_md_ctx
#define EVP_MD ghx_evp_md
#define ENGINE ghx_engine
#define EVP_MD_CTX_new ghx_evp_md_ctx_new
#define EVP_MD_CTX_free ghx_evp_md_ctx_free
#define EVP_MD_CTX_copy_ex ghx_evp_md_ctx_copy_ex
#define EVP_sha256 ghx_evp_sha256
#define EVP_DigestInit_ex ghx_evp_digest_init_ex
#define EVP_DigestUpdate ghx_evp_digest_update
#define EVP_DigestFinal_ex ghx_evp_digest_final_ex
#define EVP_Digest ghx_evp_digest
#define EVP_MAX_MD_SIZE 64

struct ghx_evp_md_ctx;
struct ghx_evp_md;
struct ghx_engine;

ghx_evp_md_ctx* ghx_evp_md_ctx_new();
void ghx_evp_md_ctx_free(ghx_evp_md_ctx* ctx);
int ghx_evp_md_ctx_copy_ex(ghx_evp_md_ctx* out, const ghx_evp_md_ctx* in);
const ghx_evp_md* ghx_evp_sha256();
int ghx_evp_digest_init_ex(ghx_evp_md_ctx* ctx, const ghx_evp_md* type, ghx_engine* engine);
int ghx_evp_digest_update(ghx_evp_md_ctx* ctx, const void* data, std::size_t n);
int ghx_evp_digest_final_ex(ghx_evp_md_ctx* ctx, unsigned char* digest, unsigned int* n);
int ghx_evp_digest(const void* data, std::size_t count, unsigned char* digest, unsigned int* n, const ghx_evp_md* type,
                   ghx_engine* engine);
