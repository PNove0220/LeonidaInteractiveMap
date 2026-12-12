#pragma once
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace lmap {

// Lightweight, zero-dependency RFC8259 UTF-8 JSON DOM parser + serializer
struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<Json> arr;
    std::map<std::string, Json> obj;

    bool isNull() const { return type == Type::Null; }
    bool isBool() const { return type == Type::Bool; }
    bool isNumber() const { return type == Type::Number; }
    bool isString() const { return type == Type::String; }
    bool isArray() const { return type == Type::Array; }
    bool isObject() const { return type == Type::Object; }

    const Json* get(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }

    std::string getString(const std::string& key, const std::string& def = "") const {
        if (auto* v = get(key); v && v->isString()) return v->str;
        return def;
    }

    double getNumber(const std::string& key, double def = 0.0) const {
        if (auto* v = get(key); v && v->isNumber()) return v->num;
        return def;
    }

    int64_t getInt(const std::string& key, int64_t def = 0) const {
        if (auto* v = get(key); v && v->isNumber()) return static_cast<int64_t>(v->num);
        return def;
    }

    static bool parse(const std::string& src, Json& out) {
        size_t pos = 0;
        if (src.size() >= 3 && static_cast<unsigned char>(src[0]) == 0xEF &&
            static_cast<unsigned char>(src[1]) == 0xBB && static_cast<unsigned char>(src[2]) == 0xBF) {
            pos = 3;
        }
        return parseValue(src, pos, out);
    }

    static std::string escape(const std::string& s) {
        std::string r;
        r.reserve(s.size() + 2);
        r.push_back('"');
        for (unsigned char c : s) {
            switch (c) {
                case '"': r += "\\\""; break;
                case '\\': r += "\\\\"; break;
                case '\b': r += "\\b"; break;
                case '\f': r += "\\f"; break;
                case '\n': r += "\\n"; break;
                case '\r': r += "\\r"; break;
                case '\t': r += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        r += buf;
                    } else {
                        r.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        r.push_back('"');
        return r;
    }

private:
    static void skipWs(const std::string& s, size_t& i) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    static bool parseHex4(const std::string& s, size_t& i, uint32_t& out) {
        if (i + 4 > s.size()) return false;
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(10 + c - 'A');
            else return false;
        }
        out = v;
        return true;
    }

    static bool parseString(const std::string& s, size_t& i, std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out.clear();
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\') {
                if (i >= s.size()) return false;
                char e = s[i++];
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
                        uint32_t cp = 0;
                        if (!parseHex4(s, i, cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && i + 2 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                            size_t saved = i;
                            i += 2;
                            uint32_t lo = 0;
                            if (parseHex4(s, i, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                            } else {
                                i = saved;
                            }
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    static bool parseValue(const std::string& s, size_t& i, Json& out) {
        skipWs(s, i);
        if (i >= s.size()) return false;
        char c = s[i];
        if (c == '"') {
            out = Json{};
            out.type = Type::String;
            return parseString(s, i, out.str);
        }
        if (c == '{') {
            out = Json{};
            out.type = Type::Object;
            ++i;
            skipWs(s, i);
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            while (i < s.size()) {
                skipWs(s, i);
                std::string k;
                if (!parseString(s, i, k)) return false;
                skipWs(s, i);
                if (i >= s.size() || s[i] != ':') return false;
                ++i;
                Json val;
                if (!parseValue(s, i, val)) return false;
                out.obj[std::move(k)] = std::move(val);
                skipWs(s, i);
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            out = Json{};
            out.type = Type::Array;
            ++i;
            skipWs(s, i);
            if (i < s.size() && s[i] == ']') { ++i; return true; }
            while (i < s.size()) {
                Json val;
                if (!parseValue(s, i, val)) return false;
                out.arr.push_back(std::move(val));
                skipWs(s, i);
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; return true; }
                return false;
            }
            return false;
        }
        if (s.compare(i, 4, "true") == 0) {
            out = Json{}; out.type = Type::Bool; out.b = true; i += 4; return true;
        }
        if (s.compare(i, 5, "false") == 0) {
            out = Json{}; out.type = Type::Bool; out.b = false; i += 5; return true;
        }
        if (s.compare(i, 4, "null") == 0) {
            out = Json{}; out.type = Type::Null; i += 4; return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char* start = s.c_str() + i;
            char* end = nullptr;
            double v = std::strtod(start, &end);
            if (end == start) return false;
            out = Json{}; out.type = Type::Number; out.num = v;
            i = static_cast<size_t>(end - s.c_str());
            return true;
        }
        return false;
    }
};

}  // namespace lmap
