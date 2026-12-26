#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace smc {

class JsonValue {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;

    JsonValue() : data_(std::monostate{}) {}
    JsonValue(std::nullptr_t) : data_(std::monostate{}) {}
    JsonValue(bool b) : data_(b) {}
    JsonValue(int n) : data_(static_cast<double>(n)) {}
    JsonValue(int64_t n) : data_(static_cast<double>(n)) {}
    JsonValue(double n) : data_(n) {}
    JsonValue(const char* s) : data_(std::string(s ? s : "")) {}
    JsonValue(std::string s) : data_(std::move(s)) {}
    JsonValue(Array a) : data_(std::move(a)) {}
    JsonValue(Object o) : data_(std::move(o)) {}

    Type type() const {
        if (std::holds_alternative<std::monostate>(data_)) return Type::Null;
        if (std::holds_alternative<bool>(data_)) return Type::Bool;
        if (std::holds_alternative<double>(data_)) return Type::Number;
        if (std::holds_alternative<std::string>(data_)) return Type::String;
        if (std::holds_alternative<Array>(data_)) return Type::Array;
        return Type::Object;
    }

    bool isNull() const { return type() == Type::Null; }
    bool isBool() const { return type() == Type::Bool; }
    bool isNumber() const { return type() == Type::Number; }
    bool isString() const { return type() == Type::String; }
    bool isArray() const { return type() == Type::Array; }
    bool isObject() const { return type() == Type::Object; }

    bool asBool(bool fallback = false) const {
        return isBool() ? std::get<bool>(data_) : fallback;
    }

    double asNumber(double fallback = 0.0) const {
        return isNumber() ? std::get<double>(data_) : fallback;
    }

    int asInt(int fallback = 0) const {
        if (!isNumber()) return fallback;
        double v = std::get<double>(data_);
        if (!std::isfinite(v)) return fallback;
        return static_cast<int>(std::llround(v));
    }

    int64_t asInt64(int64_t fallback = 0) const {
        if (!isNumber()) return fallback;
        double v = std::get<double>(data_);
        if (!std::isfinite(v)) return fallback;
        return static_cast<int64_t>(std::llround(v));
    }

    const std::string& asString() const {
        static const std::string empty;
        return isString() ? std::get<std::string>(data_) : empty;
    }

    const Array& asArray() const {
        static const Array empty;
        return isArray() ? std::get<Array>(data_) : empty;
    }

    const Object& asObject() const {
        static const Object empty;
        return isObject() ? std::get<Object>(data_) : empty;
    }

    const JsonValue* get(const std::string& key) const {
        if (!isObject()) return nullptr;
        const auto& obj = std::get<Object>(data_);
        auto it = obj.find(key);
        return (it != obj.end()) ? &it->second : nullptr;
    }

    std::string dump(int indent = 2) const {
        std::string out;
        writeTo(out, indent, 0);
        return out;
    }

    static bool parse(const std::string& input, JsonValue& out, std::string* err = nullptr) {
        Parser p(input);
        p.skipWs();
        if (!p.parseValue(out, 0)) {
            if (err) *err = p.error;
            return false;
        }
        p.skipWs();
        if (p.pos != p.src.size()) {
            if (err) *err = "Unexpected trailing characters";
            return false;
        }
        return true;
    }

private:
    std::variant<std::monostate, bool, double, std::string, Array, Object> data_;

    static void appendEscapedString(std::string& out, const std::string& s) {
        out.push_back('"');
        for (unsigned char c : s) {
            switch (c) {
                case '"':  out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        static const char hex[] = "0123456789abcdef";
                        out += "\\u00";
                        out.push_back(hex[(c >> 4) & 0xF]);
                        out.push_back(hex[c & 0xF]);
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        out.push_back('"');
    }

    void writeTo(std::string& out, int indent, int depth) const {
        auto pad = [&](int d) {
            if (indent > 0) out.append(static_cast<size_t>(indent * d), ' ');
        };
        switch (type()) {
            case Type::Null:
                out += "null";
                break;
            case Type::Bool:
                out += std::get<bool>(data_) ? "true" : "false";
                break;
            case Type::Number: {
                double v = std::get<double>(data_);
                if (!std::isfinite(v)) {
                    out += "0";
                } else {
                    std::ostringstream oss;
                    oss << std::setprecision(12) << v;
                    out += oss.str();
                }
                break;
            }
            case Type::String:
                appendEscapedString(out, std::get<std::string>(data_));
                break;
            case Type::Array: {
                const auto& arr = std::get<Array>(data_);
                if (arr.empty()) {
                    out += "[]";
                    break;
                }
                out.push_back('[');
                if (indent > 0) out.push_back('\n');
                for (size_t i = 0; i < arr.size(); ++i) {
                    pad(depth + 1);
                    arr[i].writeTo(out, indent, depth + 1);
                    if (i + 1 < arr.size()) out.push_back(',');
                    if (indent > 0) out.push_back('\n');
                }
                pad(depth);
                out.push_back(']');
                break;
            }
            case Type::Object: {
                const auto& obj = std::get<Object>(data_);
                if (obj.empty()) {
                    out += "{}";
                    break;
                }
                out.push_back('{');
                if (indent > 0) out.push_back('\n');
                size_t idx = 0;
                for (const auto& [k, v] : obj) {
                    pad(depth + 1);
                    appendEscapedString(out, k);
                    out += (indent > 0) ? ": " : ":";
                    v.writeTo(out, indent, depth + 1);
                    if (++idx < obj.size()) out.push_back(',');
                    if (indent > 0) out.push_back('\n');
                }
                pad(depth);
                out.push_back('}');
                break;
            }
        }
    }

    struct Parser {
        const std::string& src;
        size_t pos = 0;
        std::string error;

        explicit Parser(const std::string& s) : src(s) {}

        void skipWs() {
            while (pos < src.size()) {
                char c = src[pos];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                    ++pos;
                } else {
                    break;
                }
            }
        }

        bool match(const char* lit) {
            size_t i = 0;
            while (lit[i] != '\0') {
                if (pos + i >= src.size() || src[pos + i] != lit[i]) return false;
                ++i;
            }
            pos += i;
            return true;
        }

        bool parseHex4(uint32_t& code) {
            if (pos + 4 > src.size()) return false;
            code = 0;
            for (int i = 0; i < 4; ++i) {
                char c = src[pos++];
                code <<= 4;
                if (c >= '0' && c <= '9') code |= static_cast<uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') code |= static_cast<uint32_t>(10 + c - 'a');
                else if (c >= 'A' && c <= 'F') code |= static_cast<uint32_t>(10 + c - 'A');
                else return false;
            }
            return true;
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

        bool parseString(std::string& out) {
            if (pos >= src.size() || src[pos] != '"') {
                error = "Expected '\"'";
                return false;
            }
            ++pos;
            out.clear();
            while (pos < src.size()) {
                unsigned char c = static_cast<unsigned char>(src[pos++]);
                if (c == '"') return true;
                if (c == '\\') {
                    if (pos >= src.size()) {
                        error = "Unterminated escape sequence";
                        return false;
                    }
                    char e = src[pos++];
                    switch (e) {
                        case '"':  out.push_back('"'); break;
                        case '\\': out.push_back('\\'); break;
                        case '/':  out.push_back('/'); break;
                        case 'b':  out.push_back('\b'); break;
                        case 'f':  out.push_back('\f'); break;
                        case 'n':  out.push_back('\n'); break;
                        case 'r':  out.push_back('\r'); break;
                        case 't':  out.push_back('\t'); break;
                        case 'u': {
                            uint32_t cp = 0;
                            if (!parseHex4(cp)) {
                                error = "Invalid unicode escape";
                                return false;
                            }
                            if (cp >= 0xD800 && cp <= 0xDBFF && pos + 2 <= src.size() &&
                                src[pos] == '\\' && src[pos + 1] == 'u') {
                                size_t saved = pos;
                                pos += 2;
                                uint32_t low = 0;
                                if (parseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                } else {
                                    pos = saved;
                                }
                            }
                            appendUtf8(out, cp);
                            break;
                        }
                        default:
                            error = "Invalid escape character";
                            return false;
                    }
                } else if (c < 0x20) {
                    error = "Control character in string";
                    return false;
                } else {
                    out.push_back(static_cast<char>(c));
                }
            }
            error = "Unterminated string";
            return false;
        }

        bool parseNumber(double& out) {
            size_t start = pos;
            if (pos < src.size() && src[pos] == '-') ++pos;
            if (pos >= src.size() || !std::isdigit(static_cast<unsigned char>(src[pos]))) {
                error = "Invalid number";
                return false;
            }
            if (src[pos] == '0') {
                ++pos;
            } else {
                while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
            }
            if (pos < src.size() && src[pos] == '.') {
                ++pos;
                if (pos >= src.size() || !std::isdigit(static_cast<unsigned char>(src[pos]))) {
                    error = "Invalid fraction in number";
                    return false;
                }
                while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
            }
            if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                ++pos;
                if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                if (pos >= src.size() || !std::isdigit(static_cast<unsigned char>(src[pos]))) {
                    error = "Invalid exponent in number";
                    return false;
                }
                while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
            }
            try {
                out = std::stod(src.substr(start, pos - start));
                return std::isfinite(out);
            } catch (...) {
                error = "Number out of range";
                return false;
            }
        }

        bool parseValue(JsonValue& out, int depth) {
            if (depth > 64) {
                error = "JSON nesting too deep";
                return false;
            }
            skipWs();
            if (pos >= src.size()) {
                error = "Unexpected end of JSON";
                return false;
            }
            char c = src[pos];
            if (c == 'n') {
                if (!match("null")) { error = "Invalid literal"; return false; }
                out = JsonValue(nullptr);
                return true;
            }
            if (c == 't') {
                if (!match("true")) { error = "Invalid literal"; return false; }
                out = JsonValue(true);
                return true;
            }
            if (c == 'f') {
                if (!match("false")) { error = "Invalid literal"; return false; }
                out = JsonValue(false);
                return true;
            }
            if (c == '"') {
                std::string s;
                if (!parseString(s)) return false;
                out = JsonValue(std::move(s));
                return true;
            }
            if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
                double n = 0.0;
                if (!parseNumber(n)) return false;
                out = JsonValue(n);
                return true;
            }
            if (c == '[') {
                ++pos;
                Array arr;
                skipWs();
                if (pos < src.size() && src[pos] == ']') {
                    ++pos;
                    out = JsonValue(std::move(arr));
                    return true;
                }
                while (true) {
                    JsonValue elem;
                    if (!parseValue(elem, depth + 1)) return false;
                    arr.push_back(std::move(elem));
                    skipWs();
                    if (pos < src.size() && src[pos] == ',') {
                        ++pos;
                        continue;
                    }
                    if (pos < src.size() && src[pos] == ']') {
                        ++pos;
                        out = JsonValue(std::move(arr));
                        return true;
                    }
                    error = "Expected ',' or ']'";
                    return false;
                }
            }
            if (c == '{') {
                ++pos;
                Object obj;
                skipWs();
                if (pos < src.size() && src[pos] == '}') {
                    ++pos;
                    out = JsonValue(std::move(obj));
                    return true;
                }
                while (true) {
                    skipWs();
                    std::string key;
                    if (!parseString(key)) return false;
                    skipWs();
                    if (pos >= src.size() || src[pos] != ':') {
                        error = "Expected ':'";
                        return false;
                    }
                    ++pos;
                    JsonValue val;
                    if (!parseValue(val, depth + 1)) return false;
                    obj[std::move(key)] = std::move(val);
                    skipWs();
                    if (pos < src.size() && src[pos] == ',') {
                        ++pos;
                        continue;
                    }
                    if (pos < src.size() && src[pos] == '}') {
                        ++pos;
                        out = JsonValue(std::move(obj));
                        return true;
                    }
                    error = "Expected ',' or '}'";
                    return false;
                }
            }
            error = "Unexpected character in JSON";
            return false;
        }
    };
};

}  // namespace smc
