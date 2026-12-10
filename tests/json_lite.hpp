// Minimal JSON reader for the test runners. Handles objects, arrays,
// numbers, strings and literals, which is all the test vectors use.
// The vector files may be truncated mid-array, so the caller parses one
// top-level object at a time and stops at the first incomplete one.
#ifndef JSON_LITE_HPP
#define JSON_LITE_HPP

#include <cctype>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct JsonValue {
    enum class Type { Null, Number, String, Array, Object, Bool } type = Type::Null;
    double number = 0;
    bool boolean = false;
    std::string text;
    std::vector<JsonValue> items;
    std::map<std::string, JsonValue> fields;

    const JsonValue& operator[](const std::string& key) const {
        static const JsonValue empty;
        auto it = fields.find(key);
        return it == fields.end() ? empty : it->second;
    }
    long long asInt() const { return (long long)number; }
    bool has(const std::string& key) const { return fields.count(key) != 0; }
};

class JsonReader {
public:
    JsonReader(const char* data, size_t size) : p(data), end(data + size) {}

    // Moves past the leading '[' of a top-level array.
    bool enterArray() {
        skip();
        if (p < end && *p == '[') { ++p; return true; }
        return false;
    }

    // Reads the next element of the array entered above.
    bool nextElement(JsonValue& out) {
        skip();
        if (p < end && *p == ',') { ++p; skip(); }
        if (p >= end || *p == ']') return false;
        const char* save = p;
        if (!parse(out)) { p = save; return false; }
        return true;
    }

private:
    const char* p;
    const char* end;

    void skip() { while (p < end && std::isspace((unsigned char)*p)) ++p; }

    bool parse(JsonValue& v) {
        skip();
        if (p >= end) return false;
        char c = *p;
        if (c == '{') return parseObject(v);
        if (c == '[') return parseArray(v);
        if (c == '"') { v.type = JsonValue::Type::String; return parseString(v.text); }
        if (c == 't' || c == 'f' || c == 'n') return parseLiteral(v);
        return parseNumber(v);
    }

    bool parseLiteral(JsonValue& v) {
        auto match = [&](const char* word) {
            size_t n = std::char_traits<char>::length(word);
            if ((size_t)(end - p) < n) return false;
            if (std::string(p, n) != word) return false;
            p += n;
            return true;
        };
        if (match("true")) { v.type = JsonValue::Type::Bool; v.boolean = true; return true; }
        if (match("false")) { v.type = JsonValue::Type::Bool; v.boolean = false; return true; }
        if (match("null")) { v.type = JsonValue::Type::Null; return true; }
        return false;
    }

    bool parseNumber(JsonValue& v) {
        const char* start = p;
        while (p < end && (std::isdigit((unsigned char)*p) || *p == '-' || *p == '+' ||
                           *p == '.' || *p == 'e' || *p == 'E')) ++p;
        if (p == start || p >= end) return false;
        v.type = JsonValue::Type::Number;
        v.number = std::strtod(std::string(start, p).c_str(), nullptr);
        return true;
    }

    bool parseString(std::string& out) {
        ++p;
        out.clear();
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) { ++p; }
            out.push_back(*p++);
        }
        if (p >= end) return false;
        ++p;
        return true;
    }

    bool parseArray(JsonValue& v) {
        v.type = JsonValue::Type::Array;
        ++p;
        skip();
        if (p < end && *p == ']') { ++p; return true; }
        while (p < end) {
            JsonValue item;
            if (!parse(item)) return false;
            v.items.push_back(std::move(item));
            skip();
            if (p < end && *p == ',') { ++p; continue; }
            if (p < end && *p == ']') { ++p; return true; }
            return false;
        }
        return false;
    }

    bool parseObject(JsonValue& v) {
        v.type = JsonValue::Type::Object;
        ++p;
        skip();
        if (p < end && *p == '}') { ++p; return true; }
        while (p < end) {
            skip();
            std::string key;
            if (p >= end || *p != '"' || !parseString(key)) return false;
            skip();
            if (p >= end || *p != ':') return false;
            ++p;
            JsonValue item;
            if (!parse(item)) return false;
            v.fields[key] = std::move(item);
            skip();
            if (p < end && *p == ',') { ++p; continue; }
            if (p < end && *p == '}') { ++p; return true; }
            return false;
        }
        return false;
    }
};

#endif
