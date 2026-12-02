// json.hpp - dependency-free JSON DOM, parser and writer.
// Kept small on purpose: settings files are tiny and this must build with MSVC and mingw.
#pragma once

#include <string>
#include <vector>
#include <utility>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dj {

class Value {
public:
    enum class T { Null, Bool, Num, Str, Arr, Obj };

    T t = T::Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;

    Value() = default;
    Value(bool v) : t(T::Bool), b(v) {}
    Value(double v) : t(T::Num), n(v) {}
    Value(int v) : t(T::Num), n((double)v) {}
    Value(const char* v) : t(T::Str), s(v ? v : "") {}
    Value(std::string v) : t(T::Str), s(std::move(v)) {}

    static Value object() { Value v; v.t = T::Obj; return v; }
    static Value array()  { Value v; v.t = T::Arr; return v; }

    bool isObj() const { return t == T::Obj; }
    bool isArr() const { return t == T::Arr; }
    bool isNum() const { return t == T::Num; }
    bool isStr() const { return t == T::Str; }

    size_t size() const {
        if (t == T::Arr) return arr.size();
        if (t == T::Obj) return obj.size();
        return 0;
    }

    Value& operator[](const std::string& k) {
        if (t != T::Obj) { t = T::Obj; arr.clear(); obj.clear(); s.clear(); }
        for (auto& kv : obj) if (kv.first == k) return kv.second;
        obj.emplace_back(k, Value());
        return obj.back().second;
    }

    const Value* find(const std::string& k) const {
        if (t != T::Obj) return nullptr;
        for (auto& kv : obj) if (kv.first == k) return &kv.second;
        return nullptr;
    }

    bool has(const std::string& k) const { return find(k) != nullptr; }

    double num(const std::string& k, double def) const {
        const Value* v = find(k);
        return (v && v->t == T::Num) ? v->n : def;
    }
    bool boolean(const std::string& k, bool def) const {
        const Value* v = find(k);
        if (!v) return def;
        if (v->t == T::Bool) return v->b;
        if (v->t == T::Num) return v->n != 0;
        return def;
    }
    std::string str(const std::string& k, const std::string& def) const {
        const Value* v = find(k);
        return (v && v->t == T::Str) ? v->s : def;
    }
    Value& at(size_t i) { return arr[i]; }
    const Value& at(size_t i) const { return arr[i]; }
    void push(Value v) { if (t != T::Arr) { t = T::Arr; obj.clear(); } arr.push_back(std::move(v)); }

    // ---- writer ----
    std::string dump(int indent = 2) const {
        std::string out;
        write(out, indent, 0);
        out.push_back('\n');
        return out;
    }

    // ---- parser ----
    static bool parse(const std::string& text, Value& out, std::string* err = nullptr) {
        Parser p{ text.c_str(), text.c_str() + text.size() };
        p.ws();
        if (!p.value(out)) {
            if (err) *err = p.err.empty() ? "parse error" : p.err;
            return false;
        }
        p.ws();
        if (p.c != p.end) {
            if (err) *err = "trailing data";
            return false;
        }
        return true;
    }

private:
    static void escapeTo(std::string& out, const std::string& v) {
        out.push_back('"');
        for (unsigned char c : v) {
            switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", c); out += buf; }
                else out.push_back((char)c);
            }
        }
        out.push_back('"');
    }

    static void writeNum(std::string& out, double v) {
        if (!std::isfinite(v)) { out += "0"; return; }
        char buf[40];
        if (v == (double)(long long)v && std::fabs(v) < 1e15) std::snprintf(buf, sizeof buf, "%lld", (long long)v);
        else std::snprintf(buf, sizeof buf, "%.10g", v);
        out += buf;
    }

    void write(std::string& out, int indent, int depth) const {
        auto pad = [&](int d) { if (indent > 0) { out.push_back('\n'); out.append((size_t)(d * indent), ' '); } };
        switch (t) {
        case T::Null: out += "null"; break;
        case T::Bool: out += b ? "true" : "false"; break;
        case T::Num:  writeNum(out, n); break;
        case T::Str:  escapeTo(out, s); break;
        case T::Arr:
            if (arr.empty()) { out += "[]"; break; }
            out.push_back('[');
            for (size_t i = 0; i < arr.size(); i++) {
                if (i) out.push_back(',');
                pad(depth + 1);
                arr[i].write(out, indent, depth + 1);
            }
            pad(depth);
            out.push_back(']');
            break;
        case T::Obj:
            if (obj.empty()) { out += "{}"; break; }
            out.push_back('{');
            for (size_t i = 0; i < obj.size(); i++) {
                if (i) out.push_back(',');
                pad(depth + 1);
                escapeTo(out, obj[i].first);
                out += indent > 0 ? ": " : ":";
                obj[i].second.write(out, indent, depth + 1);
            }
            pad(depth);
            out.push_back('}');
            break;
        }
    }

    struct Parser {
        const char* c;
        const char* end;
        std::string err;

        void ws() {
            while (c < end) {
                char ch = *c;
                if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') ++c;
                else if (ch == '/' && c + 1 < end && c[1] == '/') { while (c < end && *c != '\n') ++c; }
                else break;
            }
        }

        bool lit(const char* s) {
            size_t n = std::strlen(s);
            if ((size_t)(end - c) < n || std::strncmp(c, s, n) != 0) return false;
            c += n;
            return true;
        }

        static void utf8(std::string& out, unsigned cp) {
            if (cp < 0x80) out.push_back((char)cp);
            else if (cp < 0x800) {
                out.push_back((char)(0xC0 | (cp >> 6)));
                out.push_back((char)(0x80 | (cp & 0x3F)));
            } else if (cp < 0x10000) {
                out.push_back((char)(0xE0 | (cp >> 12)));
                out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back((char)(0x80 | (cp & 0x3F)));
            } else {
                out.push_back((char)(0xF0 | (cp >> 18)));
                out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back((char)(0x80 | (cp & 0x3F)));
            }
        }

        bool hex4(unsigned& out) {
            if (end - c < 4) return false;
            unsigned v = 0;
            for (int i = 0; i < 4; i++) {
                char ch = *c++;
                v <<= 4;
                if (ch >= '0' && ch <= '9') v |= (unsigned)(ch - '0');
                else if (ch >= 'a' && ch <= 'f') v |= (unsigned)(ch - 'a' + 10);
                else if (ch >= 'A' && ch <= 'F') v |= (unsigned)(ch - 'A' + 10);
                else return false;
            }
            out = v;
            return true;
        }

        bool string(std::string& out) {
            if (c >= end || *c != '"') return false;
            ++c;
            while (c < end) {
                unsigned char ch = (unsigned char)*c++;
                if (ch == '"') return true;
                if (ch == '\\') {
                    if (c >= end) return false;
                    char e = *c++;
                    switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        unsigned cp = 0;
                        if (!hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && end - c >= 6 && c[0] == '\\' && c[1] == 'u') {
                            c += 2;
                            unsigned lo = 0;
                            if (!hex4(lo)) return false;
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                        utf8(out, cp);
                        break;
                    }
                    default: return false;
                    }
                } else {
                    out.push_back((char)ch);
                }
            }
            return false;
        }

        bool number(double& out) {
            const char* start = c;
            if (c < end && (*c == '-' || *c == '+')) ++c;
            while (c < end && ((*c >= '0' && *c <= '9') || *c == '.' || *c == 'e' || *c == 'E' || *c == '-' || *c == '+')) ++c;
            if (start == c) return false;
            char buf[64];
            size_t len = (size_t)(c - start);
            if (len >= sizeof buf) len = sizeof buf - 1;
            std::memcpy(buf, start, len);
            buf[len] = 0;
            out = std::strtod(buf, nullptr);
            return true;
        }

        bool value(Value& v) {
            ws();
            if (c >= end) { err = "unexpected end"; return false; }
            char ch = *c;
            if (ch == '{') {
                ++c; v.t = Value::T::Obj;
                ws();
                if (c < end && *c == '}') { ++c; return true; }
                for (;;) {
                    ws();
                    std::string key;
                    if (!string(key)) { err = "bad key"; return false; }
                    ws();
                    if (c >= end || *c != ':') { err = "expected ':'"; return false; }
                    ++c;
                    Value child;
                    if (!value(child)) return false;
                    v.obj.emplace_back(std::move(key), std::move(child));
                    ws();
                    if (c < end && *c == ',') { ++c; continue; }
                    if (c < end && *c == '}') { ++c; return true; }
                    err = "expected ',' or '}'";
                    return false;
                }
            }
            if (ch == '[') {
                ++c; v.t = Value::T::Arr;
                ws();
                if (c < end && *c == ']') { ++c; return true; }
                for (;;) {
                    Value child;
                    if (!value(child)) return false;
                    v.arr.push_back(std::move(child));
                    ws();
                    if (c < end && *c == ',') { ++c; continue; }
                    if (c < end && *c == ']') { ++c; return true; }
                    err = "expected ',' or ']'";
                    return false;
                }
            }
            if (ch == '"') { v.t = Value::T::Str; return string(v.s); }
            if (lit("true"))  { v.t = Value::T::Bool; v.b = true;  return true; }
            if (lit("false")) { v.t = Value::T::Bool; v.b = false; return true; }
            if (lit("null"))  { v.t = Value::T::Null; return true; }
            v.t = Value::T::Num;
            return number(v.n);
        }
    };
};

} // namespace dj
