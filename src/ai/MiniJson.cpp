#include "ai/MiniJson.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <windows.h>

namespace tamado {

namespace {

constexpr int kMaxJsonDepth = 64;

void AppendUtf8Codepoint(uint32_t cp, std::string& out) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JsonParser {
public:
    explicit JsonParser(const std::string& input) : s_(input) {}

    bool Parse(JsonValue& out, std::string* err) {
        SkipWs();
        if (!ParseValue(out, 0, err)) {
            return false;
        }
        SkipWs();
        if (pos_ != s_.size()) {
            if (err) *err = "Trailing characters after JSON value";
            return false;
        }
        return true;
    }

private:
    void SkipWs() {
        while (pos_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool ParseHex4(uint32_t& out) {
        if (pos_ + 4 > s_.size()) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        out = v;
        return true;
    }

    bool ParseString(std::string& out, std::string* err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            if (err) *err = "Expected '\"'";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                if (err) *err = "Control character inside string";
                return false;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= s_.size()) {
                if (err) *err = "Unterminated escape";
                return false;
            }
            const char esc = s_[pos_++];
            switch (esc) {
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
                if (!ParseHex4(cp)) {
                    if (err) *err = "Invalid \\u escape";
                    return false;
                }
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                        pos_ += 2;
                        uint32_t low = 0;
                        if (!ParseHex4(low) || low < 0xDC00 || low > 0xDFFF) {
                            if (err) *err = "Invalid UTF-16 surrogate pair";
                            return false;
                        }
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                    } else {
                        if (err) *err = "Lone high surrogate";
                        return false;
                    }
                }
                AppendUtf8Codepoint(cp, out);
                break;
            }
            default:
                if (err) *err = "Unknown escape sequence";
                return false;
            }
        }
        if (err) *err = "Unterminated string";
        return false;
    }

    bool ParseNumber(JsonValue& out, std::string* err) {
        const size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) {
            if (err) *err = "Invalid number";
            return false;
        }
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                ++pos_;
            }
        } else {
            if (err) *err = "Invalid number";
            return false;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                if (err) *err = "Invalid fraction in number";
                return false;
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                ++pos_;
            }
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                if (err) *err = "Invalid exponent in number";
                return false;
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                ++pos_;
            }
        }

        const std::string numStr = s_.substr(start, pos_ - start);
        char* endPtr = nullptr;
        const double val = std::strtod(numStr.c_str(), &endPtr);
        if (endPtr == numStr.c_str() || !std::isfinite(val)) {
            if (err) *err = "Number out of range";
            return false;
        }
        out.type = JsonType::Number;
        out.numVal = val;
        return true;
    }

    bool ParseValue(JsonValue& out, int depth, std::string* err) {
        if (depth > kMaxJsonDepth) {
            if (err) *err = "Max JSON nesting depth exceeded";
            return false;
        }
        SkipWs();
        if (pos_ >= s_.size()) {
            if (err) *err = "Unexpected end of JSON";
            return false;
        }

        const char c = s_[pos_];
        if (c == '{') {
            return ParseObject(out, depth + 1, err);
        }
        if (c == '[') {
            return ParseArray(out, depth + 1, err);
        }
        if (c == '"') {
            out.type = JsonType::String;
            return ParseString(out.strVal, err);
        }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.type = JsonType::Bool;
            out.boolVal = true;
            return true;
        }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.type = JsonType::Bool;
            out.boolVal = false;
            return true;
        }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.type = JsonType::Null;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return ParseNumber(out, err);
        }

        if (err) *err = "Unexpected token in JSON";
        return false;
    }

    bool ParseArray(JsonValue& out, int depth, std::string* err) {
        ++pos_; // '['
        out.type = JsonType::Array;
        out.arrVal.clear();
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (pos_ < s_.size()) {
            JsonValue elem;
            if (!ParseValue(elem, depth, err)) return false;
            out.arrVal.push_back(std::move(elem));
            SkipWs();
            if (pos_ >= s_.size()) {
                if (err) *err = "Unterminated array";
                return false;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (s_[pos_] != ',') {
                if (err) *err = "Expected ',' or ']'";
                return false;
            }
            ++pos_;
        }
        if (err) *err = "Unterminated array";
        return false;
    }

    bool ParseObject(JsonValue& out, int depth, std::string* err) {
        ++pos_; // '{'
        out.type = JsonType::Object;
        out.objVal.clear();
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (pos_ < s_.size()) {
            SkipWs();
            std::string key;
            if (!ParseString(key, err)) return false;
            SkipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                if (err) *err = "Expected ':' after key";
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!ParseValue(val, depth, err)) return false;
            out.objVal[std::move(key)] = std::move(val);
            SkipWs();
            if (pos_ >= s_.size()) {
                if (err) *err = "Unterminated object";
                return false;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (s_[pos_] != ',') {
                if (err) *err = "Expected ',' or '}'";
                return false;
            }
            ++pos_;
        }
        if (err) *err = "Unterminated object";
        return false;
    }

    const std::string& s_;
    size_t pos_ = 0;
};

} // namespace

const JsonValue* JsonValue::Get(const std::string& key) const {
    if (type != JsonType::Object) return nullptr;
    auto it = objVal.find(key);
    if (it == objVal.end()) return nullptr;
    return &it->second;
}

std::string JsonValue::AsString(const std::string& fallback) const {
    return (type == JsonType::String) ? strVal : fallback;
}

double JsonValue::AsDouble(double fallback) const {
    return (type == JsonType::Number) ? numVal : fallback;
}

int64_t JsonValue::AsInt64(int64_t fallback) const {
    if (type == JsonType::Number) return static_cast<int64_t>(std::llround(numVal));
    return fallback;
}

int JsonValue::AsInt(int fallback) const {
    if (type == JsonType::Number) return static_cast<int>(std::llround(numVal));
    return fallback;
}

bool JsonValue::AsBool(bool fallback) const {
    return (type == JsonType::Bool) ? boolVal : fallback;
}

const std::vector<JsonValue>& JsonValue::ArrayItems() const {
    static const std::vector<JsonValue> kEmpty;
    return (type == JsonType::Array) ? arrVal : kEmpty;
}

const std::map<std::string, JsonValue>& JsonValue::ObjectItems() const {
    static const std::map<std::string, JsonValue> kEmpty;
    return (type == JsonType::Object) ? objVal : kEmpty;
}

bool ParseJson(const std::string& input, JsonValue& out, std::string* err) {
    out = JsonValue{};
    JsonParser parser(input);
    return parser.Parse(out, err);
}

std::string EscapeJsonString(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

} // namespace tamado
