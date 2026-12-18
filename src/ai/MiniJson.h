#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace tamado {

enum class JsonType {
    Null,
    Bool,
    Number,
    String,
    Array,
    Object
};

struct JsonValue {
    JsonType type = JsonType::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::map<std::string, JsonValue> objVal;

    bool IsNull() const { return type == JsonType::Null; }
    bool IsBool() const { return type == JsonType::Bool; }
    bool IsNumber() const { return type == JsonType::Number; }
    bool IsString() const { return type == JsonType::String; }
    bool IsArray() const { return type == JsonType::Array; }
    bool IsObject() const { return type == JsonType::Object; }

    const JsonValue* Get(const std::string& key) const;
    std::string AsString(const std::string& fallback = "") const;
    double AsDouble(double fallback = 0.0) const;
    int64_t AsInt64(int64_t fallback = 0) const;
    int AsInt(int fallback = 0) const;
    bool AsBool(bool fallback = false) const;

    const std::vector<JsonValue>& ArrayItems() const;
    const std::map<std::string, JsonValue>& ObjectItems() const;
};

bool ParseJson(const std::string& input, JsonValue& out, std::string* err = nullptr);
std::string EscapeJsonString(const std::string& s);

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);

} // namespace tamado
