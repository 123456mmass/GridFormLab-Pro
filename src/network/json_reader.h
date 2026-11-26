#ifndef GFL_HYBRID_NETWORK_JSON_READER_H
#define GFL_HYBRID_NETWORK_JSON_READER_H

#include <string>
#include <utility>
#include <vector>

namespace gfl::net {

struct JsonValue {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type = Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::vector<std::pair<std::string, JsonValue>> obj_val;

    const JsonValue* find(const char* key) const;
    bool as_number(double& out) const;
    bool as_int(int& out) const;
    bool as_bool(bool& out) const;
    bool as_string(std::string& out) const;
};

// Decode IEEE-754 big-endian hexfloat token ("0x..." with 16 hex digits) bit-identically.
bool decode_hex_double(const std::string& tok, double& out);

// Encode double to "0x..." bit-exact token or standard JSON literal.
std::string encode_hex_double(double v);
std::string json_escape(const std::string& s);

bool parse_json(const std::string& text, JsonValue& root_out, std::string& err_out);
bool parse_json_file(const std::string& path, JsonValue& root_out, std::string& err_out);

} // namespace gfl::net

#endif // GFL_HYBRID_NETWORK_JSON_READER_H
