// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Compact JSON DOM built for speed on very large FNF charts (millions of numbers).
// All values live in one flat array; arrays/objects reference a contiguous run of
// child indices, so parsing allocates only a handful of growing vectors.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace json {

enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };

struct Value {
    Type type = Type::Null;
    bool b = false;
    union {
        double num;
        struct { uint32_t start, count; } r;  // String: bytes in pool; Array/Object: kids
    };
    Value() : num(0) {}
};

class Document {
public:
    bool parse(std::string_view text, std::string* err = nullptr);
    const Value& root() const { return vals_[root_]; }

    // Object lookup (linear; objects in charts are small). Returns nullptr if absent.
    const Value* get(const Value& obj, std::string_view key) const;
    size_t size(const Value& v) const { return (v.type == Type::Array || v.type == Type::Object) ? v.r.count : 0; }
    const Value& at(const Value& arr, size_t i) const { return vals_[kids_[arr.r.start + i]]; }
    // Object entries: key i and value i.
    std::string_view keyAt(const Value& obj, size_t i) const { return str(vals_[kids_[obj.r.start + 2 * i]]); }
    const Value& valAt(const Value& obj, size_t i) const { return vals_[kids_[obj.r.start + 2 * i + 1]]; }

    std::string_view str(const Value& v) const {
        return v.type == Type::String ? std::string_view(pool_.data() + v.r.start, v.r.count) : std::string_view();
    }
    static double num(const Value* v, double def) {
        if (!v) return def;
        if (v->type == Type::Number) return v->num;
        if (v->type == Type::Bool) return v->b ? 1.0 : 0.0;
        return def;
    }
    static bool boolean(const Value* v, bool def) {
        if (!v) return def;
        if (v->type == Type::Bool) return v->b;
        if (v->type == Type::Number) return v->num != 0.0;
        return def;
    }
    std::string_view strOr(const Value* v, std::string_view def) const {
        return (v && v->type == Type::String) ? str(*v) : def;
    }
    // A value written back as JSON text (no spaces); appended to `out`.
    void dump(const Value& v, std::string& out) const;
    static void dumpString(std::string_view s, std::string& out);
    static void dumpNumber(double d, std::string& out);

private:
    uint32_t parseValue(int depth);
    bool parseString(uint32_t& start, uint32_t& count);
    // Whitespace (often runs of tabs and newlines: charts are saved indented)
    // here, inline; comments, which are rare, in skipComment().
    void skipWs() {
        while (p_ < end_) {
            const unsigned char c = (unsigned char)*p_;
            if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
                ++p_;
            } else {
                if (c != '/' || !skipComment()) return;
            }
        }
    }
    bool skipComment();  // true: one was skipped
    bool fail(const char* msg);

    std::vector<Value> vals_;
    std::vector<uint32_t> kids_;
    std::vector<uint32_t> stack_;
    std::string pool_;
    const char* p_ = nullptr;
    const char* end_ = nullptr;
    const char* begin_ = nullptr;
    uint32_t root_ = 0;
    bool ok_ = true;
    std::string err_;
};

// The number at p (no space before it), as Document::parse reads one: where
// it ends, or null when no digits are there. Values come out as the parser's.
const char* parseNumber(const char* p, const char* end, double& out);

// What std::to_chars(general) without a precision writes - the shortest
// digits that read back as the same double, scientific when its exponent is
// below -4 or from 6 up - made with printf's %e and %f in the "C" locale, for
// standard libraries without floating-point to_chars (Apple's and the
// Android NDK's libc++, GCC 10's libstdc++).
std::string generalNumber(double d);

}  // namespace json
