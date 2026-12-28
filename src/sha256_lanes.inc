// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// One SHA-256 kernel of GH_LANES messages at a time, a lane each:
// sha256_many.cpp includes this once per way, the vector type and its
// operations defined before. The lanes' states are kept word by word
// (word i of lane j at st[i * GH_LANES + j]); n blocks of each lane's
// cursor hashed.
GH_LANES_ATTR void GH_LANES_NAME(uint32_t* st, Cursor* c, size_t n) {
    GH_V s[8];
    for (int i = 0; i < 8; ++i) s[i] = GH_LOADU(st + GH_LANES * i);
    for (; n; --n) {
        GH_V w[16];
        GH_LOAD_BLOCKS(w, c);  // word i of each lane's next block in w[i], each cursor moved on
        GH_V a = s[0], b = s[1], cc = s[2], d = s[3], e = s[4], f = s[5], g = s[6], h = s[7];
// A round, its message word made first past the sixteenth (the state's
// letters turned each round instead of moved).
#define GH_R(a, b, c, d, e, f, g, h, i)                                                                         \
    {                                                                                                           \
        if ((i) >= 16)                                                                                          \
            w[(i)&15] = GH_ADD(GH_ADD(w[(i)&15], GH_SIG0(w[((i) + 1) & 15])),                                   \
                               GH_ADD(w[((i) + 9) & 15], GH_SIG1(w[((i) + 14) & 15])));                         \
        const GH_V t1 = GH_ADD(GH_ADD(h, GH_SUM1(e)), GH_ADD(GH_CH(e, f, g), GH_ADD(w[(i)&15], GH_SET1(kK[i])))); \
        const GH_V t2 = GH_ADD(GH_SUM0(a), GH_MAJ(a, b, c));                                                    \
        d = GH_ADD(d, t1);                                                                                      \
        h = GH_ADD(t1, t2);                                                                                     \
    }
#define GH_R8(i)                                                                                               \
    GH_R(a, b, cc, d, e, f, g, h, (i)) GH_R(h, a, b, cc, d, e, f, g, (i) + 1) GH_R(g, h, a, b, cc, d, e, f, (i) + 2) \
    GH_R(f, g, h, a, b, cc, d, e, (i) + 3) GH_R(e, f, g, h, a, b, cc, d, (i) + 4)                                  \
    GH_R(d, e, f, g, h, a, b, cc, (i) + 5) GH_R(cc, d, e, f, g, h, a, b, (i) + 6)                                  \
    GH_R(b, cc, d, e, f, g, h, a, (i) + 7)
        GH_R8(0) GH_R8(8) GH_R8(16) GH_R8(24) GH_R8(32) GH_R8(40) GH_R8(48) GH_R8(56)
#undef GH_R8
#undef GH_R
        s[0] = GH_ADD(s[0], a);
        s[1] = GH_ADD(s[1], b);
        s[2] = GH_ADD(s[2], cc);
        s[3] = GH_ADD(s[3], d);
        s[4] = GH_ADD(s[4], e);
        s[5] = GH_ADD(s[5], f);
        s[6] = GH_ADD(s[6], g);
        s[7] = GH_ADD(s[7], h);
    }
    for (int i = 0; i < 8; ++i) GH_STOREU(st + GH_LANES * i, s[i]);
}
