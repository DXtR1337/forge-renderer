// SPDX-License-Identifier: MIT
#pragma once
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// The same small JSON value type is used by shot files, stdio and receipts.
// No expression evaluation, filesystem references or shell substitutions.
namespace forge::film {
struct Json {
    enum Type { Null, Bool, Number, Text, List, Object };
    Type type = Null;
    std::string str;
    std::vector<Json> list;
    std::map<std::string, Json> fields;
    Json() = default;
    explicit Json(Type t) : type(t) {}
    Json(const std::string& value) : type(Text), str(value) {}
    Json(const char* value) : Json(std::string(value)) {}
    Json(bool b) : type(Bool), str(b ? "true" : "false") {}
    Json(int n) : type(Number), str(std::to_string(n)) {}
    Json(std::uint64_t n) : type(Number), str(std::to_string(n)) {}
    Json(double n) : type(Number) {
        if (!std::isfinite(n))
            throw std::runtime_error("Expected a finite number");
        std::ostringstream s;
        s.imbue(std::locale::classic());
        s << std::setprecision(15) << n;
        str = s.str();
    }
    static Json object() { return Json(Object); }
    static Json array() { return Json(List); }
    bool has(const std::string& k) const { return fields.count(k) != 0; }
    Json& operator[](const std::string& key) {
        if (type != Object)
            throw std::runtime_error("Expected a JSON object");
        return fields[key];
    }
    const Json& at(const std::string& key) const {
        auto it = fields.find(key);
        if (it == fields.end())
            throw std::runtime_error("Missing field " + key);
        return it->second;
    }
    const std::string& text(const std::string& key) const {
        if (type != Text)
            throw std::runtime_error(key + " must be a string");
        return str;
    }
    std::string get(const std::string& key, const std::string& fallback) const {
        return has(key) ? at(key).text(key) : fallback;
    }
    double real(const std::string& key, double lo, double hi) const {
        std::istringstream s(str);
        s.imbue(std::locale::classic());
        double d;
        if (type != Number || !(s >> d) || !s.eof() || !std::isfinite(d) || d < lo || d > hi) {
            std::ostringstream range;
            range << key << " must be a number in [" << lo << ", " << hi << ']';
            throw std::runtime_error(range.str());
        }
        return d;
    }
    int integer(const std::string& key, int lo, int hi) const {
        double n = real(key, lo, hi);
        if (n != std::trunc(n))
            throw std::runtime_error(key + " must be an integer");
        return int(n);
    }
    int getInt(const std::string& key, int def, int lo, int hi) const {
        return has(key) ? at(key).integer(key, lo, hi) : def;
    }
    void only(const std::string& name, std::initializer_list<const char*> keys) const {
        if (type != Object)
            throw std::runtime_error(name + " must be an object");
        for (auto& it : fields) {
            bool found = false;
            for (auto key : keys)
                found |= it.first == key;
            if (!found)
                throw std::runtime_error("Unknown field " + name + "." + it.first.substr(0, 60));
        }
    }
    static std::string quote(const std::string& s) {
        std::string out = "\"";
        constexpr char hex[] = "0123456789abcdef";
        for (unsigned char c : s) {
            if (c == '"' || c == '\\')
                out += '\\';
            if (c < 32) {
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 15];
            } else
                out += char(c);
        }
        return out + '"';
    }
    std::string dump() const {
        if (type == Null)
            return "null";
        if (type == Number || type == Bool)
            return str;
        if (type == Text)
            return quote(str);
        std::string s = type == List ? "[" : "{";
        for (const auto& v : list) {
            if (s.size() != 1)
                s += ',';
            s += v.dump();
        }
        for (const auto& kv : fields) {
            if (s.size() != 1)
                s += ',';
            s += quote(kv.first) + ":" + kv.second.dump();
        }
        return s + (type == List ? ']' : '}');
    }
    // `room` multiplies the limits of a document, for files that a program wrote.
    static Json parse(const std::string&, size_t room = 1);
};

class JsonReader {
    const std::string& s;
    size_t i = 0, nodes = 0, room = 1;
    [[noreturn]] void error(const std::string& why) const {
        throw std::runtime_error("JSON byte " + std::to_string(i) + ": " + why);
    }
    char peek() const { return i < s.size() ? s[i] : 0; }
    void space() {
        while (peek() == ' ' || peek() == '\n' || peek() == '\r' || peek() == '\t')
            ++i;
    }
    bool take(char c) {
        if (peek() != c)
            return false;
        ++i;
        return true;
    }
    void need(char c) {
        if (!take(c))
            error(std::string("Expected '") + c + "'");
    }
    bool digit() const { return peek() >= '0' && peek() <= '9'; }
    void digits() {
        if (!digit())
            error("Expected digits");
        while (digit())
            ++i;
    }
    unsigned quad() {
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = peek();
            if (digit())
                v = v * 16 + (c - '0');
            else if (c >= 'a' && c <= 'f')
                v = v * 16 + (c - 'a') + 10;
            else if (c >= 'A' && c <= 'F')
                v = v * 16 + (c - 'A') + 10;
            else
                error("Invalid Unicode escape");
            ++i;
        }
        return v;
    }
    std::string quoted() {
        need('"');
        std::string b;
        while (!take('"')) {
            if (static_cast<unsigned char>(peek()) < 32)
                error("Unterminated string or unescaped control");
            if (!take('\\')) {
                unsigned char c = s[i++];
                b += char(c);
                if (c < 128)
                    continue;
                if (c < 194 || c > 244)
                    error("Invalid UTF-8");
                int extra = c < 224 ? 1 : c < 240 ? 2 : 3;
                unsigned n = c & (63 >> extra);
                for (int j = 0; j < extra; ++j) {
                    unsigned char v = peek();
                    if ((v & 192) != 128)
                        error("Invalid UTF-8 continuation");
                    b += s[i++];
                    n = 64 * n + (v & 63);
                }
                if ((extra == 2 && n < 2048) || (extra == 3 && n < 65536) || n > 0x10ffff ||
                    (n >= 0xd800 && n <= 0xdfff))
                    error("Invalid UTF-8 scalar");
            } else if (take('u')) {
                unsigned u = quad();
                if (u >= 0xd800 && u <= 0xdbff) {
                    need('\\');
                    need('u');
                    unsigned v = quad();
                    if (v < 0xdc00 || v > 0xdfff)
                        error("Invalid surrogate pair");
                    u = 0x10000 + (u - 0xd800) * 1024 + v - 0xdc00;
                }
                if (u >= 0xdc00 && u <= 0xdfff)
                    error("Invalid Unicode scalar");
                if (u < 128)
                    b += char(u);
                else {
                    if (u < 2048)
                        b += char(192 | (u >> 6));
                    else {
                        if (u < 65536)
                            b += char(224 | (u >> 12));
                        else {
                            b += char(240 | (u >> 18));
                            b += char(128 | ((u >> 12) & 63));
                        }
                        b += char(128 | ((u >> 6) & 63));
                    }
                    b += char(128 | (u & 63));
                }
            } else {
                auto k = std::string("\"\\/bfnrt").find(peek());
                if (k == std::string::npos)
                    error("Invalid escape");
                b += "\"\\/\b\f\n\r\t"[k];
                ++i;
            }
        }
        return b;
    }
    Json value(int depth) {
        if (++nodes > 65536 * room || depth > 32)
            error("Document too complex");
        space();
        if (peek() == '"')
            return Json(quoted());
        if (take('{')) {
            Json obj = Json::object();
            space();
            if (take('}'))
                return obj;
            do {
                space();
                auto key = quoted();
                if (obj.has(key))
                    error("Duplicate key");
                space();
                need(':');
                obj.fields.emplace(key, value(depth + 1));
                space();
            } while (take(','));
            need('}');
            return obj;
        }
        if (take('[')) {
            Json out = Json::array();
            space();
            if (take(']'))
                return out;
            do {
                out.list.emplace_back(value(depth + 1));
                space();
            } while (take(','));
            need(']');
            return out;
        }
        for (auto word : {"true", "false", "null"}) {
            size_t len = std::char_traits<char>::length(word);
            if (!s.compare(i, len, word)) {
                i += len;
                return word[0] == 'n' ? Json() : Json(word[0] == 't');
            }
        }
        size_t first = i;
        take('-');
        if (!take('0'))
            digits();
        if (take('.'))
            digits();
        if (take('e') || take('E')) {
            if (!take('-'))
                take('+');
            digits();
        }
        if (i - first > 64)
            error("Number too long");
        Json n(Json::Number);
        n.str = s.substr(first, i - first);
        return n;
    }

  public:
    explicit JsonReader(const std::string& input, size_t room_ = 1) : s(input), room(room_) {}
    Json read() {
        if (s.size() > 1048576 * room)
            error("JSON exceeds " + std::to_string(room) + " MiB");
        if (s.compare(0, 3, "\xef\xbb\xbf") == 0)
            i = 3;
        auto out = value(0);
        space();
        if (i != s.size())
            error("Trailing data");
        return out;
    }
};
inline Json Json::parse(const std::string& s, size_t room) {
    return JsonReader(s, room).read();
}
} // namespace forge::film
