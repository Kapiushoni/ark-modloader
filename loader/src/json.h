// Minimal JSON reader for mod manifests (RFC 8259 subset: no surrogate-pair validation).
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace json {

struct Value {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;  // file order kept

    bool IsNull() const { return type == Null; }
    bool IsString() const { return type == String; }
    bool IsArray() const { return type == Array; }
    bool IsObject() const { return type == Object; }
    bool IsNumber() const { return type == Number; }
    bool IsBool() const { return type == Bool; }

    // Member lookup; returns a static null value when missing or not an object.
    const Value& operator[](const char* key) const;
};

// Parses `text`; on failure returns false and sets `err` to "line L, column C: message".
bool Parse(const std::string& text, Value* out, std::string* err);

}  // namespace json
