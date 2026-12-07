// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Desktop GLSL turns ints into floats by itself ("float a = 1;", "uv * 2",
// "pow(x, 2)", "i < 0.5"); GLSL ES never does, so shaders written on a
// computer fail to compile on phones (issues #60 and #72: HSB SYSTEM's
// background wave, Perish's begone). explicitConversions() reads a shader
// with the types of its variables, functions, structs and macros, and writes
// out the conversions the desktop compiler makes: 2 becomes 2.0, an int
// expression float(...), an ivec2 vec2(...). What it cannot type it leaves
// as it is, and a shader it cannot read comes back unchanged.

#include "shader_glsl.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace gh {

namespace {

enum class B : uint8_t { Unknown, Void, Bool, Int, UInt, Float, Sampler, Struct };

struct Ty {
    B b = B::Unknown;
    uint8_t n = 1;  // components of a vector, columns of a matrix
    uint8_t m = 1;  // rows of a matrix (1 otherwise)
    int sid = -1;   // which struct
    bool arr = false;
    bool known() const { return b != B::Unknown; }
    bool fl() const { return b == B::Float && !arr; }
    bool intScalar() const { return (b == B::Int || b == B::UInt) && n == 1 && m == 1 && !arr; }
    bool intVec() const { return (b == B::Int || b == B::UInt) && n > 1 && m == 1 && !arr; }
    bool scalar() const { return n == 1 && m == 1 && !arr; }
    bool mat() const { return m > 1 && !arr; }
};

Ty T(B b, int n = 1, int m = 1) {
    Ty t;
    t.b = b;
    t.n = uint8_t(n);
    t.m = uint8_t(m);
    return t;
}

bool builtinType(std::string_view w, Ty& t) {
    static const std::unordered_map<std::string_view, Ty> k = [] {
        std::unordered_map<std::string_view, Ty> m;
        m["void"] = T(B::Void);
        m["bool"] = T(B::Bool);
        m["int"] = T(B::Int);
        m["uint"] = T(B::UInt);
        m["float"] = T(B::Float);
        m["vec2"] = T(B::Float, 2);
        m["vec3"] = T(B::Float, 3);
        m["vec4"] = T(B::Float, 4);
        m["ivec2"] = T(B::Int, 2);
        m["ivec3"] = T(B::Int, 3);
        m["ivec4"] = T(B::Int, 4);
        m["uvec2"] = T(B::UInt, 2);
        m["uvec3"] = T(B::UInt, 3);
        m["uvec4"] = T(B::UInt, 4);
        m["bvec2"] = T(B::Bool, 2);
        m["bvec3"] = T(B::Bool, 3);
        m["bvec4"] = T(B::Bool, 4);
        m["mat2"] = T(B::Float, 2, 2);
        m["mat3"] = T(B::Float, 3, 3);
        m["mat4"] = T(B::Float, 4, 4);
        m["mat2x2"] = T(B::Float, 2, 2);
        m["mat2x3"] = T(B::Float, 2, 3);
        m["mat2x4"] = T(B::Float, 2, 4);
        m["mat3x2"] = T(B::Float, 3, 2);
        m["mat3x3"] = T(B::Float, 3, 3);
        m["mat3x4"] = T(B::Float, 3, 4);
        m["mat4x2"] = T(B::Float, 4, 2);
        m["mat4x3"] = T(B::Float, 4, 3);
        m["mat4x4"] = T(B::Float, 4, 4);
        for (const char* s : {"sampler2D", "sampler3D", "samplerCube", "sampler2DShadow", "sampler2DArray", "isampler2D",
                              "usampler2D", "samplerExternalOES"})
            m[s] = T(B::Sampler);
        return m;
    }();
    auto it = k.find(w);
    if (it == k.end()) return false;
    t = it->second;
    return true;
}

bool qualifier(std::string_view w) {
    static const std::unordered_set<std::string_view> q = {"const",  "uniform", "varying",   "attribute", "in",     "out",
                                                          "inout",  "highp",   "mediump",   "lowp",      "flat",   "smooth",
                                                          "invariant", "centroid", "precise", "noperspective", "buffer", "shared"};
    return q.count(w) > 0;
}

struct Tok {
    enum K : uint8_t { Ident, Int, Float, Op, Pre, End } k = End;
    size_t b = 0, e = 0;
    bool decimal = false;  // an int literal written in decimal without a suffix: ".0" makes it a float
    bool fsuffix = false;  // a float literal ending in f/F (not GLSL ES 1.0)
    bool usuffix = false;  // 2u: an unsigned int
};

struct Fail {};

class Fixer {
public:
    Fixer(std::string_view src, bool es100) : s_(src), es100_(es100) {}

    std::string run() {
        lex();
        seed();
        scopes_.emplace_back();
        while (peek().k != Tok::End) topLevel();
        return apply();
    }

private:
    struct Node {
        Ty t;
        size_t b = 0, e = 0;
        size_t lit = std::string::npos;  // an int literal (or -literal): where ".0" goes
    };
    struct Fn {
        Ty ret;
        std::vector<Ty> params;
        std::vector<bool> out;
    };
    struct Struct {
        std::vector<std::pair<std::string, Ty>> fields;
    };
    struct Edit {
        size_t at = 0, len = 0;
        int kind = 0;  // 0 a literal's suffix, 1 a closing bracket, 2 an opening one, 3 a deletion
        size_t seq = 0;
        std::string text;
    };

    std::string_view s_;
    bool es100_;
    std::vector<Tok> toks_;
    size_t p_ = 0;
    std::vector<std::unordered_map<std::string, Ty>> scopes_;
    std::unordered_map<std::string, std::vector<Fn>> fns_;
    std::unordered_map<std::string, Ty> macros_, macroFns_;
    std::vector<Struct> structs_;
    std::unordered_map<std::string, int> structIds_;
    std::vector<Edit> edits_;
    Ty ret_;

    // ------------------------------------------------------------ tokens --
    static bool identStart(char c) { return std::isalpha((unsigned char)c) || c == '_'; }
    static bool identChar(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

    void lex() {
        size_t i = 0;
        bool lineStart = true;
        while (i < s_.size()) {
            const char c = s_[i];
            if (c == '\n') { lineStart = true; ++i; continue; }
            if (std::isspace((unsigned char)c)) { ++i; continue; }
            if (c == '/' && i + 1 < s_.size() && s_[i + 1] == '/') {
                while (i < s_.size() && s_[i] != '\n') ++i;
                continue;
            }
            if (c == '/' && i + 1 < s_.size() && s_[i + 1] == '*') {
                const size_t e = s_.find("*/", i + 2);
                i = e == std::string_view::npos ? s_.size() : e + 2;
                continue;
            }
            Tok t;
            t.b = i;
            if (c == '#' && lineStart) {
                while (i < s_.size() && s_[i] != '\n') {
                    if (s_[i] == '\\' && i + 1 < s_.size() && s_[i + 1] == '\n') ++i;
                    ++i;
                }
                t.k = Tok::Pre;
                t.e = i;
                toks_.push_back(t);
                continue;
            }
            lineStart = false;
            if (identStart(c)) {
                while (i < s_.size() && identChar(s_[i])) ++i;
                t.k = Tok::Ident;
            } else if (std::isdigit((unsigned char)c) || (c == '.' && i + 1 < s_.size() && std::isdigit((unsigned char)s_[i + 1]))) {
                bool isFloat = false, hex = false;
                if (c == '0' && i + 1 < s_.size() && (s_[i + 1] == 'x' || s_[i + 1] == 'X')) {
                    hex = true;
                    i += 2;
                    while (i < s_.size() && std::isxdigit((unsigned char)s_[i])) ++i;
                } else {
                    while (i < s_.size() && std::isdigit((unsigned char)s_[i])) ++i;
                    if (i < s_.size() && s_[i] == '.') {
                        isFloat = true;
                        ++i;
                        while (i < s_.size() && std::isdigit((unsigned char)s_[i])) ++i;
                    }
                    if (i < s_.size() && (s_[i] == 'e' || s_[i] == 'E')) {
                        size_t k = i + 1;
                        if (k < s_.size() && (s_[k] == '+' || s_[k] == '-')) ++k;
                        if (k < s_.size() && std::isdigit((unsigned char)s_[k])) {
                            isFloat = true;
                            i = k;
                            while (i < s_.size() && std::isdigit((unsigned char)s_[i])) ++i;
                        }
                    }
                }
                if (i < s_.size() && (s_[i] == 'f' || s_[i] == 'F') && !hex) {
                    isFloat = true;
                    t.fsuffix = true;
                    ++i;
                } else if (i < s_.size() && (s_[i] == 'u' || s_[i] == 'U')) {
                    t.usuffix = true;
                    ++i;
                }
                if (i < s_.size() && identChar(s_[i])) throw Fail{};  // 1lf, 2.0h...: not ours to read
                t.k = isFloat ? Tok::Float : Tok::Int;
                t.decimal = !isFloat && !hex && !t.usuffix && !(s_[t.b] == '0' && i - t.b > 1);  // not octal
            } else {
                static const char* kOps[] = {"<<=", ">>=", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "^^",
                                             "+=",  "-=",  "*=", "/=", "%=", "&=", "|=", "^="};
                size_t len = 1;
                for (const char* o : kOps) {
                    const size_t L = std::strlen(o);
                    if (s_.compare(i, L, o) == 0) { len = L; break; }
                }
                if (len == 1 && !std::strchr("+-*/%<>=!~&|^?:.,;()[]{}", c)) throw Fail{};
                i += len;
                t.k = Tok::Op;
            }
            t.e = i;
            toks_.push_back(t);
        }
        Tok end;
        end.k = Tok::End;
        end.b = end.e = s_.size();
        toks_.push_back(end);
    }

    const Tok& peek(size_t ahead = 0) {
        size_t q = p_;
        for (size_t k = 0;; ++q) {
            if (toks_[q].k == Tok::End) return toks_[q];
            if (toks_[q].k == Tok::Pre) continue;  // directives are read by skipPre()
            if (k++ == ahead) return toks_[q];
        }
    }
    std::string_view text(const Tok& t) const { return s_.substr(t.b, t.e - t.b); }
    bool is(std::string_view w, size_t ahead = 0) {
        const Tok& t = peek(ahead);
        return (t.k == Tok::Op || t.k == Tok::Ident) && text(t) == w;
    }
    // The next token, after reading the directives before it.
    const Tok& next() {
        skipPre();
        if (toks_[p_].k == Tok::End) throw Fail{};
        return toks_[p_++];
    }
    void expect(std::string_view w) {
        if (text(next()) != w) throw Fail{};
    }
    bool accept(std::string_view w) {
        if (!is(w)) return false;
        next();
        return true;
    }
    void skipPre() {
        while (toks_[p_].k == Tok::Pre) define(toks_[p_++]);
    }

    // #define NAME value / #define NAME(a, b) value: what the value is.
    void define(const Tok& t) {
        std::string_view d = text(t);
        d.remove_prefix(1);
        while (!d.empty() && (d.front() == ' ' || d.front() == '\t')) d.remove_prefix(1);
        if (d.substr(0, 6) != "define") return;
        d.remove_prefix(6);
        while (!d.empty() && (d.front() == ' ' || d.front() == '\t')) d.remove_prefix(1);
        size_t k = 0;
        while (k < d.size() && identChar(d[k])) ++k;
        if (k == 0) return;
        const std::string name(d.substr(0, k));
        const bool fn = k < d.size() && d[k] == '(';
        std::string_view body = d.substr(k);
        std::vector<std::string> params;
        if (fn) {
            const size_t close = body.find(')');
            if (close == std::string_view::npos) return;
            std::string_view ps = body.substr(1, close - 1);
            while (!ps.empty()) {
                size_t c = ps.find(',');
                std::string_view one = ps.substr(0, c);
                while (!one.empty() && std::isspace((unsigned char)one.front())) one.remove_prefix(1);
                while (!one.empty() && std::isspace((unsigned char)one.back())) one.remove_suffix(1);
                params.emplace_back(one);
                if (c == std::string_view::npos) break;
                ps.remove_prefix(c + 1);
            }
            body = body.substr(close + 1);
        }
        // The value's type, read by a copy of the parser over the value alone
        // (the macro's parameters unknown); edits inside directives are dropped.
        Ty ty;
        try {
            const size_t off = size_t(body.data() - s_.data());
            Fixer sub(s_, es100_);
            Fixer part(body, es100_);
            part.lex();
            for (Tok x : part.toks_) {
                if (x.k == Tok::Pre) continue;
                x.b += off;
                x.e += off;
                sub.toks_.push_back(x);
            }
            sub.scopes_ = scopes_;
            sub.fns_ = fns_;
            sub.macros_ = macros_;
            sub.macroFns_ = macroFns_;
            sub.structs_ = structs_;
            sub.structIds_ = structIds_;
            sub.globalsSeed_ = globalsSeed_;
            sub.scopes_.emplace_back();
            for (const std::string& prm : params) sub.scopes_.back()[prm] = Ty();
            if (sub.peek().k != Tok::End) {
                Node n = sub.expr();
                if (sub.peek().k == Tok::End) ty = n.t;
            }
        } catch (const Fail&) {
        }
        if (fn) {
            macroFns_[name] = ty;
            macros_.erase(name);
        } else {
            macros_[name] = ty;
            macroFns_.erase(name);
        }
    }
    // ------------------------------------------------------------- types --
    void seed() {
        auto& g = globalsSeed_;
        g["openfl_TextureCoordv"] = T(B::Float, 2);
        g["openfl_TextureSize"] = T(B::Float, 2);
        g["openfl_Alphav"] = T(B::Float);
        g["openfl_ColorMultiplierv"] = T(B::Float, 4);
        g["openfl_ColorOffsetv"] = T(B::Float, 4);
        g["bitmap"] = T(B::Sampler);
        g["texture0"] = T(B::Sampler);
        g["fragTexCoord"] = T(B::Float, 2);
        g["fragColor"] = T(B::Float, 4);
        g["colDiffuse"] = T(B::Float, 4);
        g["iResolution"] = T(B::Float, 3);
        g["iTime"] = T(B::Float);
        g["gh_FragColor"] = T(B::Float, 4);
        g["gl_FragColor"] = T(B::Float, 4);
        g["gl_FragCoord"] = T(B::Float, 4);
        g["gl_PointCoord"] = T(B::Float, 2);
        g["gl_FrontFacing"] = T(B::Bool);
        g["hasTransform"] = T(B::Bool);
        g["hasColorTransform"] = T(B::Bool);
        g["openfl_HasColorTransform"] = T(B::Bool);
        g["gh_flipY"] = T(B::Float);
        g["gh_premul"] = T(B::Float);
    }
    std::unordered_map<std::string, Ty> globalsSeed_;

    Ty lookup(const std::string& name) {
        for (size_t i = scopes_.size(); i-- > 0;) {
            auto it = scopes_[i].find(name);
            if (it != scopes_[i].end()) return it->second;
        }
        if (auto it = macros_.find(name); it != macros_.end()) return it->second;
        if (auto it = globalsSeed_.find(name); it != globalsSeed_.end()) return it->second;
        return Ty();
    }
    bool isTypeName(std::string_view w) {
        Ty t;
        return builtinType(w, t) || structIds_.count(std::string(w));
    }
    Ty typeOf(std::string_view w) {
        Ty t;
        if (builtinType(w, t)) return t;
        auto it = structIds_.find(std::string(w));
        if (it == structIds_.end()) throw Fail{};
        t.b = B::Struct;
        t.sid = it->second;
        return t;
    }

    // ------------------------------------------------------- conversions --
    size_t seq_ = 0;
    void edit(size_t at, int kind, std::string text, size_t len = 0) {
        Edit e;
        e.at = at;
        e.kind = kind;
        e.text = std::move(text);
        e.len = len;
        e.seq = seq_++;
        edits_.push_back(std::move(e));
    }
    void wrap(Node& x, const std::string& fn) {
        edit(x.b, 2, fn + "(");
        edit(x.e, 1, ")");
        x.lit = std::string::npos;
    }
    // x is an int where `to` (a float type) is wanted: as the desktop compiler would.
    void toFloat(Node& x, const Ty& to) {
        if (!x.t.known() || !to.known() || to.b != B::Float || to.arr || x.t.arr) return;
        if (x.t.b != B::Int && x.t.b != B::UInt) return;
        if (x.t.scalar()) {
            if (x.lit != std::string::npos) {
                edit(x.lit, 0, ".0");
                x.lit = std::string::npos;
            } else {
                wrap(x, "float");
            }
            x.t = T(B::Float);
        } else if (x.t.m == 1 && to.m == 1 && to.n == x.t.n) {
            wrap(x, "vec" + std::to_string(int(x.t.n)));
            x.t = T(B::Float, x.t.n);
        }
    }
    // Both sides of an arithmetic or comparison operator.
    void unify(Node& a, Node& b) {
        if (a.t.fl() && (b.t.intScalar() || (b.t.intVec() && !a.t.mat() && a.t.n == b.t.n))) toFloat(b, b.t.intScalar() ? T(B::Float) : a.t);
        else if (b.t.fl() && (a.t.intScalar() || (a.t.intVec() && !b.t.mat() && b.t.n == a.t.n)))
            toFloat(a, a.t.intScalar() ? T(B::Float) : b.t);
    }
    static Ty arith(const Ty& a, const Ty& b) {
        if (!a.known() || !b.known() || a.arr || b.arr) return Ty();
        if (a.b != b.b) return Ty();
        if (a.scalar()) return b;
        if (b.scalar()) return a;
        if (a.mat() && b.mat()) return T(a.b, b.n, a.m);
        if (a.mat()) return T(a.b, a.m);  // matrix * column vector
        if (b.mat()) return T(a.b, b.n);  // row vector * matrix
        return a;
    }

    std::string apply() {
        std::stable_sort(edits_.begin(), edits_.end(), [](const Edit& x, const Edit& y) {
            if (x.at != y.at) return x.at < y.at;
            const int rx = x.kind == 3 ? 0 : x.kind == 0 ? 1 : x.kind == 1 ? 2 : 3;
            const int ry = y.kind == 3 ? 0 : y.kind == 0 ? 1 : y.kind == 1 ? 2 : 3;
            if (rx != ry) return rx < ry;
            return x.kind == 2 ? x.seq > y.seq : x.seq < y.seq;  // outer brackets open first, inner close first
        });
        std::string out;
        out.reserve(s_.size() + edits_.size() * 4);
        size_t pos = 0;
        for (const Edit& e : edits_) {
            if (e.at < pos) continue;
            out.append(s_.substr(pos, e.at - pos));
            pos = e.at;
            out += e.text;
            pos += e.len;
        }
        out.append(s_.substr(pos));
        return out;
    }

    // ------------------------------------------------------------ top level --
    void skipQualifiers() {
        for (;;) {
            if (is("layout")) {
                next();
                expect("(");
                for (int depth = 1; depth > 0;) {
                    const std::string_view w = text(next());
                    depth += w == "(" ? 1 : w == ")" ? -1 : 0;
                }
                continue;
            }
            if (peek().k == Tok::Ident && qualifier(text(peek()))) {
                next();
                continue;
            }
            return;
        }
    }

    void topLevel() {
        skipPre();
        if (peek().k == Tok::End) return;
        if (accept(";")) return;
        if (is("precision")) {
            while (text(next()) != ";") {}
            return;
        }
        skipQualifiers();
        if (is("struct")) {
            const Ty t = structDecl();
            if (!accept(";")) declarators(t);
            return;
        }
        if (peek().k != Tok::Ident) throw Fail{};
        if (!isTypeName(text(peek()))) {  // "invariant gl_Position;" and such
            while (text(next()) != ";") {}
            return;
        }
        Ty t = typeOf(text(next()));
        if (accept("[")) {  // float[3] a
            if (!is("]")) expr();
            expect("]");
            t.arr = true;
        }
        if (peek().k == Tok::Ident && is("(", 1)) {
            function(t);
            return;
        }
        declarators(t);
    }

    Ty structDecl() {
        expect("struct");
        std::string name;
        if (peek().k == Tok::Ident && !is("{")) name = std::string(text(next()));
        expect("{");
        Struct st;
        while (!accept("}")) {
            skipQualifiers();
            const Ty ft = typeOf(text(next()));
            for (;;) {
                const Tok& id = next();
                if (id.k != Tok::Ident) throw Fail{};
                Ty f = ft;
                if (accept("[")) {
                    if (!is("]")) expr();
                    expect("]");
                    f.arr = true;
                }
                st.fields.push_back({std::string(text(id)), f});
                if (accept(",")) continue;
                expect(";");
                break;
            }
        }
        structs_.push_back(std::move(st));
        Ty t;
        t.b = B::Struct;
        t.sid = int(structs_.size()) - 1;
        if (!name.empty()) structIds_[name] = t.sid;
        return t;
    }

    // name [= value] (, name [= value])* ;
    void declarators(const Ty& t) {
        for (;;) {
            const Tok& id = next();
            if (id.k != Tok::Ident) throw Fail{};
            Ty v = t;
            if (accept("[")) {
                if (!is("]")) expr();
                expect("]");
                v.arr = true;
            }
            scopes_.back()[std::string(text(id))] = v;
            if (accept("=")) {
                Node init = assign();
                toFloat(init, v);
            }
            if (accept(",")) continue;
            expect(";");
            return;
        }
    }

    void function(const Ty& ret) {
        const std::string name(text(next()));
        expect("(");
        Fn f;
        f.ret = ret;
        std::vector<std::pair<std::string, Ty>> named;
        if (!accept(")")) {
            for (;;) {
                bool out = false;
                for (;;) {
                    if (is("out") || is("inout")) out = true;
                    if (peek().k == Tok::Ident && qualifier(text(peek()))) { next(); continue; }
                    break;
                }
                Ty pt = typeOf(text(next()));
                if (pt.b == B::Void && is(")")) { next(); break; }
                std::string pname;
                if (peek().k == Tok::Ident) pname = std::string(text(next()));
                if (accept("[")) {
                    if (!is("]")) expr();
                    expect("]");
                    pt.arr = true;
                }
                f.params.push_back(pt);
                f.out.push_back(out);
                if (!pname.empty()) named.push_back({pname, pt});
                if (accept(",")) continue;
                expect(")");
                break;
            }
        }
        auto& list = fns_[name];
        bool same = false;
        for (const Fn& o : list) same = same || o.params.size() == f.params.size();
        if (!same) list.push_back(f);
        if (accept(";")) return;  // a prototype
        scopes_.emplace_back();
        for (const auto& [pn, pt] : named) scopes_.back()[pn] = pt;
        ret_ = ret;
        block(false);
        scopes_.pop_back();
        ret_ = Ty();
    }

    // ------------------------------------------------------------ statements --
    void block(bool scope = true) {
        expect("{");
        if (scope) scopes_.emplace_back();
        while (!accept("}")) statement();
        if (scope) scopes_.pop_back();
    }

    bool declarationAhead() {
        size_t k = 0;
        while (peek(k).k == Tok::Ident && qualifier(text(peek(k)))) ++k;
        const Tok& t = peek(k);
        if (t.k != Tok::Ident) return false;
        if (text(t) == "struct") return true;
        if (!isTypeName(text(t))) return false;
        const Tok& n = peek(k + 1);
        return n.k == Tok::Ident || (n.k == Tok::Op && text(n) == "[");
    }

    void localDeclaration() {
        skipQualifiers();
        if (is("struct")) {
            const Ty t = structDecl();
            if (!accept(";")) declarators(t);
            return;
        }
        Ty t = typeOf(text(next()));
        if (accept("[")) {
            if (!is("]")) expr();
            expect("]");
            t.arr = true;
        }
        declarators(t);
    }

    void statement() {
        skipPre();
        if (is("{")) { block(); return; }
        if (accept(";")) return;
        if (accept("if")) {
            expect("(");
            expr();
            expect(")");
            statement();
            if (accept("else")) statement();
            return;
        }
        if (accept("for")) {
            expect("(");
            scopes_.emplace_back();
            if (!accept(";")) {
                if (declarationAhead()) localDeclaration();
                else { expr(); expect(";"); }
            }
            if (!accept(";")) { expr(); expect(";"); }
            if (!is(")")) expr();
            expect(")");
            statement();
            scopes_.pop_back();
            return;
        }
        if (accept("while")) {
            expect("(");
            expr();
            expect(")");
            statement();
            return;
        }
        if (accept("do")) {
            statement();
            expect("while");
            expect("(");
            expr();
            expect(")");
            expect(";");
            return;
        }
        if (accept("return")) {
            if (!accept(";")) {
                Node r = expr();
                toFloat(r, ret_);
                expect(";");
            }
            return;
        }
        if (accept("break") || accept("continue") || accept("discard")) { expect(";"); return; }
        if (accept("switch")) {
            expect("(");
            expr();
            expect(")");
            expect("{");
            scopes_.emplace_back();
            while (!accept("}")) {
                if (accept("case")) { expr(); expect(":"); continue; }
                if (accept("default")) { expect(":"); continue; }
                statement();
            }
            scopes_.pop_back();
            return;
        }
        if (declarationAhead()) { localDeclaration(); return; }
        expr();
        expect(";");
    }

    // ------------------------------------------------------------ expressions --
    Node expr() {
        Node n = assign();
        while (accept(",")) {
            Node r = assign();
            n.t = r.t;
            n.e = r.e;
            n.lit = std::string::npos;
        }
        return n;
    }

    Node assign() {
        Node l = ternary();
        const Tok& t = peek();
        if (t.k != Tok::Op) return l;
        const std::string_view op = text(t);
        if (op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=") {
            next();
            Node r = assign();
            if (op == "=" ) toFloat(r, l.t);
            else if (l.t.fl() && (r.t.intScalar() || (r.t.intVec() && r.t.n == l.t.n))) toFloat(r, r.t.intScalar() ? T(B::Float) : l.t);
            l.e = r.e;
            l.lit = std::string::npos;
            return l;
        }
        if (op == "%=" || op == "<<=" || op == ">>=" || op == "&=" || op == "|=" || op == "^=") {
            next();
            Node r = assign();
            l.e = r.e;
            l.lit = std::string::npos;
        }
        return l;
    }

    Node ternary() {
        Node c = binary(0);
        if (!is("?")) return c;
        next();
        Node a = assign();
        expect(":");
        Node b = assign();
        unify(a, b);
        Node n;
        n.b = c.b;
        n.e = b.e;
        n.t = a.t.known() ? a.t : b.t;
        if (a.t.known() && b.t.known() && (a.t.b != b.t.b)) n.t = Ty();
        return n;
    }

    // Binary operators by precedence, loosest first.
    static int level(std::string_view op) {
        if (op == "||") return 1;
        if (op == "^^") return 2;
        if (op == "&&") return 3;
        if (op == "|") return 4;
        if (op == "^") return 5;
        if (op == "&") return 6;
        if (op == "==" || op == "!=") return 7;
        if (op == "<" || op == ">" || op == "<=" || op == ">=") return 8;
        if (op == "<<" || op == ">>") return 9;
        if (op == "+" || op == "-") return 10;
        if (op == "*" || op == "/" || op == "%") return 11;
        return 0;
    }

    Node binary(int minLevel) {
        Node l = unary();
        for (;;) {
            const Tok& t = peek();
            if (t.k != Tok::Op) return l;
            const std::string_view op = text(t);
            const int lv = level(op);
            if (lv == 0 || lv <= minLevel) return l;
            next();
            Node r = binary(lv);
            Node n;
            n.b = l.b;
            n.e = r.e;
            if (lv <= 3) {
                n.t = T(B::Bool);
            } else if (lv <= 6 || lv == 9 || op == "%") {
                n.t = l.t;  // bits and remainders: ints, as written
            } else if (lv <= 8) {
                if (l.t.scalar() || r.t.scalar()) unify(l, r);
                n.t = T(B::Bool);
            } else {
                unify(l, r);
                n.t = arith(l.t, r.t);
            }
            l = n;
        }
    }

    Node unary() {
        const Tok& t = peek();
        if (t.k == Tok::Op) {
            const std::string_view op = text(t);
            if (op == "-" || op == "+" || op == "!" || op == "~" || op == "++" || op == "--") {
                const size_t b = next().b;
                Node x = unary();
                x.b = b;
                if (op == "!") x.t = T(B::Bool);
                if (op != "-" && op != "+") x.lit = std::string::npos;
                return x;
            }
        }
        return postfix(primary());
    }

    Node postfix(Node x) {
        for (;;) {
            if (is("[")) {
                next();
                expr();
                x.e = next().e;  // ]
                if (text(toks_[p_ - 1]) != "]") throw Fail{};
                x.lit = std::string::npos;
                if (x.t.arr) x.t.arr = false;
                else if (x.t.mat()) x.t = T(x.t.b, x.t.m);
                else if (x.t.known() && x.t.n > 1) x.t = T(x.t.b);
                else x.t = Ty();
                continue;
            }
            if (is(".")) {
                next();
                const Tok& f = next();
                if (f.k != Tok::Ident) throw Fail{};
                const std::string_view name = text(f);
                x.e = f.e;
                x.lit = std::string::npos;
                if (name == "length" && is("(")) {
                    next();
                    x.e = next().e;
                    x.t = T(B::Int);
                    continue;
                }
                if (x.t.b == B::Struct && !x.t.arr && x.t.sid >= 0) {
                    Ty ft;
                    for (const auto& [fn, fty] : structs_[size_t(x.t.sid)].fields)
                        if (fn == name) ft = fty;
                    x.t = ft;
                } else if (x.t.known() && !x.t.arr && !x.t.mat() && name.size() <= 4) {
                    x.t = T(x.t.b, int(name.size()));
                } else {
                    x.t = Ty();
                }
                continue;
            }
            if (is("++") || is("--")) {
                x.e = next().e;
                x.lit = std::string::npos;
                continue;
            }
            return x;
        }
    }

    std::vector<Node> args() {
        std::vector<Node> a;
        expect("(");
        if (accept(")")) return a;
        if (is("void") && is(")", 1)) { next(); next(); return a; }
        for (;;) {
            a.push_back(assign());
            if (accept(",")) continue;
            expect(")");
            return a;
        }
    }

    Node primary() {
        const Tok& t = next();
        Node n;
        n.b = t.b;
        n.e = t.e;
        if (t.k == Tok::Int) {
            n.t = T(t.usuffix ? B::UInt : B::Int);
            if (t.decimal) n.lit = t.e;
            return n;
        }
        if (t.k == Tok::Float) {
            n.t = T(B::Float);
            if (t.fsuffix && es100_) edit(t.e - 1, 3, "", 1);  // 1.0f: GLSL ES 1.0 has no suffix
            return n;
        }
        if (t.k == Tok::Op) {
            if (text(t) != "(") throw Fail{};
            Node in = expr();
            n.e = next().e;
            if (text(toks_[p_ - 1]) != ")") throw Fail{};
            n.t = in.t;
            n.lit = in.lit;
            return n;
        }
        if (t.k != Tok::Ident) throw Fail{};
        const std::string name(text(t));
        if (name == "true" || name == "false") {
            n.t = T(B::Bool);
            return n;
        }
        if (isTypeName(name)) {  // a constructor: vec2(...), float[3](...), Light(...)
            Ty ty = typeOf(name);
            bool array = false;
            if (accept("[")) {
                if (!is("]")) expr();
                expect("]");
                array = true;
            }
            std::vector<Node> a = args();
            n.e = toks_[p_ - 1].e;
            if (array) {
                for (Node& x : a) toFloat(x, ty);
                ty.arr = true;
            } else if (ty.b == B::Struct && ty.sid >= 0) {
                const auto& fields = structs_[size_t(ty.sid)].fields;
                for (size_t i = 0; i < a.size() && i < fields.size(); ++i) toFloat(a[i], fields[i].second);
            }
            n.t = ty;
            return n;
        }
        if (is("(")) {
            std::vector<Node> a = args();
            n.e = toks_[p_ - 1].e;
            n.t = call(name, a);
            return n;
        }
        n.t = lookup(name);
        return n;
    }

    // ---------------------------------------------------------------- calls --
    static bool floatOnly(std::string_view f) {
        static const std::unordered_set<std::string_view> k = {
            "radians", "degrees", "sin",   "cos",   "tan",         "asin",        "acos",      "atan",       "sinh",   "cosh",
            "tanh",    "asinh",   "acosh", "atanh", "pow",         "exp",         "log",       "exp2",       "log2",   "sqrt",
            "inversesqrt", "floor", "ceil", "fract", "mod",        "mix",         "step",      "smoothstep", "normalize",
            "faceforward", "reflect", "refract", "round", "roundEven", "trunc",   "dFdx",      "dFdy",       "fwidth", "length",
            "distance", "dot",    "cross", "modf",  "isnan",       "isinf"};
        return k.count(f) > 0;
    }
    static bool samples(std::string_view f) {
        static const std::unordered_set<std::string_view> k = {
            "texture2D", "texture", "texture2DProj", "textureProj", "textureLod", "texture2DLod", "texture2DLodEXT",
            "textureCube", "flixel_texture2D", "gh_tex", "gh_texLod", "textureGrad", "shadow2D"};
        return k.count(f) > 0;
    }

    Ty call(const std::string& name, std::vector<Node>& a) {
        if (auto it = fns_.find(name); it != fns_.end()) {
            const Fn* pick = nullptr;
            for (const Fn& f : it->second)
                if (f.params.size() == a.size()) {
                    if (pick) return Ty();  // overloads with as many parameters: leave the arguments
                    pick = &f;
                }
            if (!pick) return Ty();
            for (size_t i = 0; i < a.size(); ++i)
                if (!pick->out[i]) toFloat(a[i], pick->params[i]);
            return pick->ret;
        }
        if (auto it = macroFns_.find(name); it != macroFns_.end()) return it->second;
        if (samples(name) || name == "gh_texBitmap") {
            for (size_t i = name == "gh_texBitmap" ? 0 : 1; i < a.size(); ++i)
                toFloat(a[i], a[i].t.intVec() ? T(B::Float, a[i].t.n) : T(B::Float));
            return T(B::Float, 4);
        }
        if (name == "texelFetch" || name == "textureOffset" || name == "textureLodOffset") return T(B::Float, 4);
        if (name == "textureSize") return T(B::Int, 2);
        // The widest float argument, the one the result follows.
        auto widest = [&] {
            Ty w;
            for (const Node& x : a)
                if (x.t.fl() && (!w.known() || x.t.n > w.n || x.t.m > w.m)) w = x.t;
            return w;
        };
        auto toFloats = [&] {
            for (Node& x : a)
                if (x.t.intScalar()) toFloat(x, T(B::Float));
                else if (x.t.intVec()) toFloat(x, T(B::Float, x.t.n));
        };
        if (floatOnly(name)) {
            for (const Node& x : a)
                if (!x.t.known()) {
                    // Literals still become floats when the rest is unknown:
                    // no float-only function takes an int.
                    for (Node& y : a)
                        if (y.t.intScalar() && y.lit != std::string::npos) toFloat(y, T(B::Float));
                    return name == "length" || name == "distance" || name == "dot" ? T(B::Float) : Ty();
                }
            toFloats();
            if (name == "length" || name == "distance" || name == "dot") return T(B::Float);
            if (name == "cross") return T(B::Float, 3);
            if (name == "isnan" || name == "isinf") return T(B::Bool, a.empty() ? 1 : a[0].t.n);
            return widest();
        }
        if (name == "abs" || name == "sign" || name == "min" || name == "max" || name == "clamp") {
            bool anyFloat = false, allKnown = true;
            for (const Node& x : a) {
                anyFloat = anyFloat || x.t.fl();
                allKnown = allKnown && x.t.known();
            }
            if (!allKnown) return Ty();
            if (anyFloat) {
                toFloats();
                return widest();
            }
            return a.empty() ? Ty() : a[0].t;
        }
        if (name == "any" || name == "all") return T(B::Bool);
        if (name == "not" || name == "lessThan" || name == "lessThanEqual" || name == "greaterThan" ||
            name == "greaterThanEqual" || name == "equal" || name == "notEqual")
            return a.empty() ? Ty() : T(B::Bool, a[0].t.n);
        if (name == "determinant") return T(B::Float);
        if (name == "transpose" || name == "inverse" || name == "matrixCompMult") return a.empty() ? Ty() : a[0].t;
        if (name == "floatBitsToInt") return a.empty() ? Ty() : T(B::Int, a[0].t.n);
        if (name == "floatBitsToUint") return a.empty() ? Ty() : T(B::UInt, a[0].t.n);
        if (name == "intBitsToFloat" || name == "uintBitsToFloat") return a.empty() ? Ty() : T(B::Float, a[0].t.n);
        return Ty();
    }
};

}  // namespace

std::string explicitConversions(std::string_view glsl, bool es100) {
    try {
        Fixer f(glsl, es100);
        return f.run();
    } catch (const Fail&) {
        return std::string(glsl);
    }
}

}  // namespace gh
