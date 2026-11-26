#include "network/json_reader.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gfl::net {

bool decode_hex_double(const std::string& s, double& out) {
    if (s.size() != 18 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X'))
        return false;
    uint64_t u = 0;
    for (int k = 2; k < 18; ++k) {
        const char c = s[static_cast<size_t>(k)];
        u <<= 4;
        if (c >= '0' && c <= '9')      u |= static_cast<uint64_t>(c - '0');
        else if (c >= 'a' && c <= 'f') u |= static_cast<uint64_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') u |= static_cast<uint64_t>(c - 'A' + 10);
        else return false;
    }
    std::memcpy(&out, &u, sizeof(double));
    return true;
}

std::string encode_hex_double(double v) {
    uint64_t u = 0;
    std::memcpy(&u, &v, sizeof(double));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%016llx", static_cast<unsigned long long>(u));
    return std::string(buf);
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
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
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

const JsonValue* JsonValue::find(const char* key) const {
    if (type != Object || !key) return nullptr;
    for (const auto& kv : obj_val) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

bool JsonValue::as_number(double& out) const {
    if (type == Number) {
        out = num_val;
        return true;
    }
    if (type == String) {
        if (decode_hex_double(str_val, out)) return true;
        if (str_val == "inf" || str_val == "Infinity") {
            out = INFINITY;
            return true;
        }
        if (str_val == "-inf" || str_val == "-Infinity") {
            out = -INFINITY;
            return true;
        }
    }
    return false;
}

bool JsonValue::as_int(int& out) const {
    double v = 0.0;
    if (!as_number(v) || !std::isfinite(v)) return false;
    out = static_cast<int>(std::llround(v));
    return true;
}

bool JsonValue::as_bool(bool& out) const {
    if (type == Bool) {
        out = bool_val;
        return true;
    }
    double v = 0.0;
    if (as_number(v) && std::isfinite(v)) {
        out = (v != 0.0);
        return true;
    }
    return false;
}

bool JsonValue::as_string(std::string& out) const {
    if (type == String) {
        out = str_val;
        return true;
    }
    return false;
}

namespace {

class Parser {
public:
    Parser(const char* data, size_t len) : p_(data), end_(data + len), start_(data) {}

    bool parse(JsonValue& root, std::string& err) {
        // Strip UTF-8 BOM if present
        if (static_cast<size_t>(end_ - p_) >= 3 &&
            static_cast<unsigned char>(p_[0]) == 0xEF &&
            static_cast<unsigned char>(p_[1]) == 0xBB &&
            static_cast<unsigned char>(p_[2]) == 0xBF) {
            p_ += 3;
        }
        if (!parse_value(root, 0, err)) return false;
        skip_ws();
        if (p_ != end_) {
            err = "trailing tokens after JSON root";
            return false;
        }
        return true;
    }

private:
    const char* p_;
    const char* end_;
    const char* start_;

    void skip_ws() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r'))
            ++p_;
    }

    bool consume_lit(const char* w) {
        const size_t n = std::strlen(w);
        if (static_cast<size_t>(end_ - p_) >= n && std::memcmp(p_, w, n) == 0) {
            p_ += n;
            return true;
        }
        return false;
    }

    bool fail_at(std::string& err, const char* msg) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "JSON error at byte %zu: %s",
                      static_cast<size_t>(p_ - start_), msg);
        err = buf;
        return false;
    }

    bool parse_string(std::string& out, std::string& err) {
        skip_ws();
        if (p_ >= end_ || *p_ != '"') return fail_at(err, "expected '\"'");
        ++p_;
        out.clear();
        while (p_ < end_ && *p_ != '"') {
            char c = *p_++;
            if (c == '\\') {
                if (p_ >= end_) return fail_at(err, "unterminated escape");
                char e = *p_++;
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
                        if (end_ - p_ < 4) return fail_at(err, "short \\u escape");
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = *p_++;
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                            else return fail_at(err, "bad hex in \\u");
                        }
                        if (code < 0x80) {
                            out.push_back(static_cast<char>(code));
                        } else if (code < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default:
                        return fail_at(err, "invalid escape sequence");
                }
            } else {
                out.push_back(c);
            }
        }
        if (p_ >= end_ || *p_ != '"') return fail_at(err, "unterminated string");
        ++p_;
        return true;
    }

    bool parse_number(double& out, std::string& err) {
        skip_ws();
        const char* b = p_;
        if (p_ < end_ && *p_ == '-') ++p_;
        if (p_ >= end_ || !(*p_ >= '0' && *p_ <= '9'))
            return fail_at(err, "invalid number");
        while (p_ < end_ && (*p_ >= '0' && *p_ <= '9')) ++p_;
        if (p_ < end_ && *p_ == '.') {
            ++p_;
            if (p_ >= end_ || !(*p_ >= '0' && *p_ <= '9'))
                return fail_at(err, "invalid fraction");
            while (p_ < end_ && (*p_ >= '0' && *p_ <= '9')) ++p_;
        }
        if (p_ < end_ && (*p_ == 'e' || *p_ == 'E')) {
            ++p_;
            if (p_ < end_ && (*p_ == '+' || *p_ == '-')) ++p_;
            if (p_ >= end_ || !(*p_ >= '0' && *p_ <= '9'))
                return fail_at(err, "invalid exponent");
            while (p_ < end_ && (*p_ >= '0' && *p_ <= '9')) ++p_;
        }
        std::string tmp(b, p_);
        char* endptr = nullptr;
        out = std::strtod(tmp.c_str(), &endptr);
        if (endptr == tmp.c_str()) return fail_at(err, "strtod failed");
        return true;
    }

    bool parse_value(JsonValue& v, int depth, std::string& err) {
        if (depth > 64) return fail_at(err, "JSON depth limit exceeded");
        skip_ws();
        if (p_ >= end_) return fail_at(err, "unexpected end of input");
        if (*p_ == '"') {
            v = JsonValue{};
            v.type = JsonValue::String;
            return parse_string(v.str_val, err);
        }
        if (consume_lit("null")) {
            v = JsonValue{};
            v.type = JsonValue::Null;
            return true;
        }
        if (consume_lit("true")) {
            v = JsonValue{};
            v.type = JsonValue::Bool;
            v.bool_val = true;
            return true;
        }
        if (consume_lit("false")) {
            v = JsonValue{};
            v.type = JsonValue::Bool;
            v.bool_val = false;
            return true;
        }
        if (*p_ == '-' || (*p_ >= '0' && *p_ <= '9')) {
            v = JsonValue{};
            v.type = JsonValue::Number;
            return parse_number(v.num_val, err);
        }
        if (*p_ == '[') {
            v = JsonValue{};
            v.type = JsonValue::Array;
            ++p_;
            skip_ws();
            if (p_ < end_ && *p_ == ']') {
                ++p_;
                return true;
            }
            for (;;) {
                JsonValue elem;
                if (!parse_value(elem, depth + 1, err)) return false;
                v.arr_val.push_back(std::move(elem));
                skip_ws();
                if (p_ < end_ && *p_ == ',') {
                    ++p_;
                    continue;
                }
                if (p_ < end_ && *p_ == ']') {
                    ++p_;
                    return true;
                }
                return fail_at(err, "expected ',' or ']' in array");
            }
        }
        if (*p_ == '{') {
            v = JsonValue{};
            v.type = JsonValue::Object;
            ++p_;
            skip_ws();
            if (p_ < end_ && *p_ == '}') {
                ++p_;
                return true;
            }
            for (;;) {
                std::string k;
                if (!parse_string(k, err)) return false;
                skip_ws();
                if (p_ >= end_ || *p_ != ':') return fail_at(err, "expected ':'");
                ++p_;
                JsonValue val;
                if (!parse_value(val, depth + 1, err)) return false;
                v.obj_val.emplace_back(std::move(k), std::move(val));
                skip_ws();
                if (p_ < end_ && *p_ == ',') {
                    ++p_;
                    continue;
                }
                if (p_ < end_ && *p_ == '}') {
                    ++p_;
                    return true;
                }
                return fail_at(err, "expected ',' or '}' in object");
            }
        }
        return fail_at(err, "unexpected token");
    }
};

} // namespace

bool parse_json(const std::string& text, JsonValue& root_out, std::string& err_out) {
    err_out.clear();
    Parser parser(text.data(), text.size());
    return parser.parse(root_out, err_out);
}

bool parse_json_file(const std::string& path, JsonValue& root_out, std::string& err_out) {
    err_out.clear();
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) {
        err_out = "cannot open file: " + path;
        return false;
    }
    std::fseek(fp, 0, SEEK_END);
    const long sz = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (sz < 0) {
        std::fclose(fp);
        err_out = "cannot determine file size: " + path;
        return false;
    }
    std::string body;
    body.resize(static_cast<size_t>(sz));
    const size_t nread = sz > 0 ? std::fread(&body[0], 1, static_cast<size_t>(sz), fp) : 0;
    std::fclose(fp);
    body.resize(nread);
    return parse_json(body, root_out, err_out);
}

} // namespace gfl::net
