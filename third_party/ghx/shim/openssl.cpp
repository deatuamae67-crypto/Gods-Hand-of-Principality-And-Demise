// Pulseforge Rewrite's OpenSSL stand-in for the GHX decoder: SHA-256, one-shot
// and through EVP digests, on the engine's own SHA-256 (src/sha256.cpp).

#include "openssl/evp.h"
#include "openssl/sha.h"

#include <algorithm>
#include <new>

#include "sha256.hpp"

struct ghx_evp_md_ctx {
    gh::Sha256 sha;
};
struct ghx_evp_md {
    int unused;
};

unsigned char* ghx_sha256_oneshot(const unsigned char* data, std::size_t n, unsigned char* digest) {
    if (!digest) return nullptr;
    gh::Sha256 sha;
    sha.update(data, n);
    const auto d = sha.finish();
    std::copy(d.begin(), d.end(), digest);
    return digest;
}

ghx_evp_md_ctx* ghx_evp_md_ctx_new() { return new (std::nothrow) ghx_evp_md_ctx; }
void ghx_evp_md_ctx_free(ghx_evp_md_ctx* ctx) { delete ctx; }
int ghx_evp_md_ctx_copy_ex(ghx_evp_md_ctx* out, const ghx_evp_md_ctx* in) {
    if (!out || !in) return 0;
    *out = *in;
    return 1;
}
const ghx_evp_md* ghx_evp_sha256() {
    static const ghx_evp_md md{0};
    return &md;
}
int ghx_evp_digest_init_ex(ghx_evp_md_ctx* ctx, const ghx_evp_md* type, ghx_engine*) {
    if (!ctx || type != ghx_evp_sha256()) return 0;
    ctx->sha = gh::Sha256();
    return 1;
}
int ghx_evp_digest_update(ghx_evp_md_ctx* ctx, const void* data, std::size_t n) {
    if (!ctx) return 0;
    ctx->sha.update(data, n);
    return 1;
}
int ghx_evp_digest(const void* data, std::size_t count, unsigned char* digest, unsigned int* n, const ghx_evp_md* type,
                   ghx_engine*) {
    if (!digest || type != ghx_evp_sha256()) return 0;
    gh::Sha256 sha;
    sha.update(data, count);
    const auto d = sha.finish();
    std::copy(d.begin(), d.end(), digest);
    if (n) *n = 32;
    return 1;
}
int ghx_evp_digest_final_ex(ghx_evp_md_ctx* ctx, unsigned char* digest, unsigned int* n) {
    if (!ctx || !digest) return 0;
    const auto d = ctx->sha.finish();
    std::copy(d.begin(), d.end(), digest);
    if (n) *n = 32;
    return 1;
}
