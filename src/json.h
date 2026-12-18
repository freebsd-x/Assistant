#pragma once
// A small JSON value: enough to build Claude API requests and read their answers.
// Objects keep their keys in insertion order, so a request re-sent with the same
// history serializes to the same bytes (prompt caching depends on that).

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace assistant {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : type_(Type::Bool), bool_(b) {}
    Json(int n) : type_(Type::Number), num_(n) {}
    Json(int64_t n) : type_(Type::Number), num_(static_cast<double>(n)) {}
    Json(double n) : type_(Type::Number), num_(n) {}
    Json(const char* s) : type_(Type::String), str_(s) {}
    Json(std::string s) : type_(Type::String), str_(std::move(s)) {}

    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isString() const { return type_ == Type::String; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    const std::string& str() const { static const std::string empty; return type_ == Type::String ? str_ : empty; }
    double num(double fallback = 0) const { return type_ == Type::Number ? num_ : fallback; }
    bool boolean(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }

    // Arrays
    size_t size() const { return type_ == Type::Array ? items_.size() : type_ == Type::Object ? fields_.size() : 0; }
    const Json& operator[](size_t i) const { return i < items_.size() ? items_[i] : nullRef(); }
    Json& push(Json v) { type_ = Type::Array; items_.push_back(std::move(v)); return items_.back(); }
    const std::vector<Json>& items() const { return items_; }

    // Objects
    const Json& operator[](std::string_view key) const {
        for (const auto& [k, v] : fields_) if (k == key) return v;
        return nullRef();
    }
    bool has(std::string_view key) const {
        for (const auto& [k, v] : fields_) if (k == key) return true;
        return false;
    }
    Json& set(std::string key, Json v) {
        type_ = Type::Object;
        for (auto& [k, old] : fields_) if (k == key) { old = std::move(v); return old; }
        fields_.emplace_back(std::move(key), std::move(v));
        return fields_.back().second;
    }
    const std::vector<std::pair<std::string, Json>>& fields() const { return fields_; }

    std::string dump() const { std::string out; write(out); return out; }

    // Parses a whole document; on failure returns false and leaves `out` null.
    static bool parse(std::string_view text, Json& out) {
        Parser p{text, 0};
        Json v;
        if (!p.value(v, 0)) return false;
        p.ws();
        if (p.i != text.size()) return false;
        out = std::move(v);
        return true;
    }

private:
    static const Json& nullRef() { static const Json n; return n; }

    static void writeString(std::string& out, const std::string& s) {
        out += '"';
        for (unsigned char c : s) {
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
            }
        }
        out += '"';
    }

    void write(std::string& out) const {
        switch (type_) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += bool_ ? "true" : "false"; break;
        case Type::Number: {
            char buf[32];
            if (num_ == static_cast<double>(static_cast<int64_t>(num_)) && num_ < 9e15 && num_ > -9e15)
                std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(num_));
            else
                std::snprintf(buf, sizeof(buf), "%.17g", num_);
            out += buf;
            break;
        }
        case Type::String: writeString(out, str_); break;
        case Type::Array:
            out += '[';
            for (size_t i = 0; i < items_.size(); ++i) {
                if (i) out += ',';
                items_[i].write(out);
            }
            out += ']';
            break;
        case Type::Object:
            out += '{';
            for (size_t i = 0; i < fields_.size(); ++i) {
                if (i) out += ',';
                writeString(out, fields_[i].first);
                out += ':';
                fields_[i].second.write(out);
            }
            out += '}';
            break;
        }
    }

    struct Parser {
        std::string_view s;
        size_t i;
        static constexpr int kMaxDepth = 200;

        void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i; }
        bool lit(std::string_view w) {
            if (s.substr(i, w.size()) != w) return false;
            i += w.size();
            return true;
        }
        static void utf8(std::string& out, uint32_t cp) {
            if (cp < 0x80) out += static_cast<char>(cp);
            else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
            else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
            else { out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
        }
        bool hex4(uint32_t& v) {
            if (i + 4 > s.size()) return false;
            v = 0;
            for (int k = 0; k < 4; ++k) {
                char c = s[i++];
                v <<= 4;
                if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
                else return false;
            }
            return true;
        }
        bool string(std::string& out) {
            if (i >= s.size() || s[i] != '"') return false;
            ++i;
            while (i < s.size()) {
                char c = s[i++];
                if (c == '"') return true;
                if (static_cast<unsigned char>(c) < 0x20) return false;
                if (c != '\\') { out += c; continue; }
                if (i >= s.size()) return false;
                char e = s[i++];
                switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {   // a surrogate pair
                        uint32_t lo;
                        if (!lit("\\u") || !hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return false;
                    }
                    utf8(out, cp);
                    break;
                }
                default: return false;
                }
            }
            return false;
        }
        bool value(Json& out, int depth) {
            if (depth > kMaxDepth) return false;
            ws();
            if (i >= s.size()) return false;
            char c = s[i];
            if (c == '{') {
                ++i;
                out = Json::object();
                ws();
                if (i < s.size() && s[i] == '}') { ++i; return true; }
                while (true) {
                    ws();
                    std::string key;
                    if (!string(key)) return false;
                    ws();
                    if (i >= s.size() || s[i] != ':') return false;
                    ++i;
                    Json v;
                    if (!value(v, depth + 1)) return false;
                    out.fields_.emplace_back(std::move(key), std::move(v));
                    ws();
                    if (i < s.size() && s[i] == ',') { ++i; continue; }
                    if (i < s.size() && s[i] == '}') { ++i; return true; }
                    return false;
                }
            }
            if (c == '[') {
                ++i;
                out = Json::array();
                ws();
                if (i < s.size() && s[i] == ']') { ++i; return true; }
                while (true) {
                    Json v;
                    if (!value(v, depth + 1)) return false;
                    out.items_.push_back(std::move(v));
                    ws();
                    if (i < s.size() && s[i] == ',') { ++i; continue; }
                    if (i < s.size() && s[i] == ']') { ++i; return true; }
                    return false;
                }
            }
            if (c == '"') {
                std::string str;
                if (!string(str)) return false;
                out = Json(std::move(str));
                return true;
            }
            if (lit("true")) { out = Json(true); return true; }
            if (lit("false")) { out = Json(false); return true; }
            if (lit("null")) { out = Json(); return true; }
            size_t start = i;
            if (i < s.size() && s[i] == '-') ++i;
            while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '+' || s[i] == '-')) ++i;
            if (i == start) return false;
            std::string num(s.substr(start, i - start));
            char* end = nullptr;
            double d = std::strtod(num.c_str(), &end);
            if (!end || *end != '\0') return false;
            out = Json(d);
            return true;
        }
    };

    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    std::vector<Json> items_;
    std::vector<std::pair<std::string, Json>> fields_;
};

}  // namespace assistant
