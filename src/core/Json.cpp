#include <utility>
#include "core/Json.h"
#include <charconv>
#include <cmath>
#include <limits>
#include <locale.h>

namespace tsukuyomi {
template<bool O> void BasicJson<O>::destroy() noexcept {
    if (is_object()) delete data_.object;
    else if (is_array()) delete data_.array;
    else if (is_string()) delete data_.string;
}
template<bool O> void BasicJson<O>::copy(const BasicJson& other) {
    if (other.is_object()) data_.object = new object_t(*other.data_.object);
    else if (other.is_array()) data_.array = new array_t(*other.data_.array);
    else if (other.is_string()) data_.string = new std::string(*other.data_.string);
    else data_ = other.data_;
    kind_ = other.kind_;
}
template<bool O> BasicJson<O> BasicJson<O>::array(initializer_list_t values) {
    BasicJson result;
    result.data_.array = new array_t;
    result.kind_ = Kind::array;
    result.data_.array->reserve(values.size());
    for (const auto& value : values) result.data_.array->push_back(value.value());
    return result;
}
template<bool O> BasicJson<O> BasicJson<O>::object(initializer_list_t values) {
    BasicJson result;
    result.data_.object = new object_t;
    result.kind_ = Kind::object;
    for (const auto& value : values) {
        const auto& pair = value.value();
        if (!pair.is_array() || pair.size() != 2 || !pair[0].is_string()) throw type_error(301, "object initializer requires key/value pairs");
        const auto& key = pair[0].template get_ref<const std::string&>();
        if (!result.contains(key)) result[key] = pair[1];
    }
    return result;
}
template<bool O> BasicJson<O>::BasicJson(initializer_list_t values) {
    const bool pairs = std::all_of(values.begin(), values.end(), [](const auto& ref) {
        const auto& value = ref.value();
        return value.is_array() && value.size() == 2 && value[0].is_string();
    });
    auto result = pairs ? object(values) : array(values);
    swap(result);
}
template<bool O> void BasicJson<O>::requireObject(int code) {
    if (is_null()) *this = object();
    if (!is_object()) throw type_error(code, "object required");
}
template<bool O> void BasicJson<O>::requireArray(int code) {
    if (is_null()) *this = array();
    if (!is_array()) throw type_error(code, "array required");
}
template<bool O> std::size_t BasicJson<O>::size() const noexcept {
    if (is_null()) return 0;
    if (is_array()) return data_.array->size();
    if (is_object()) return data_.object->size();
    return 1;
}
template<bool O> BasicJson<O>& BasicJson<O>::operator[](std::string_view key) {
    requireObject(305);
    if constexpr (O) {
        auto it = objectFind(key);
        if (it != data_.object->end()) return it->second;
        return data_.object->emplace_back(std::string(key), BasicJson{}).second;
    } else return (*data_.object)[std::string(key)];
}
template<bool O> const BasicJson<O>& BasicJson<O>::operator[](std::string_view key) const {
    if (!is_object()) throw type_error(305, "object required");
    const auto it = objectFind(key);
    return it == data_.object->end() ? nullValue() : it->second;
}
template<bool O> BasicJson<O>& BasicJson<O>::indexAt(std::size_t index) {
    requireArray(305);
    if (index >= data_.array->size()) {
        if (index >= data_.array->max_size()) throw out_of_range(401, "array index too large");
        data_.array->resize(index + 1);
    }
    return (*data_.array)[index];
}
template<bool O> const BasicJson<O>& BasicJson<O>::indexAt(std::size_t index) const {
    if (!is_array()) throw type_error(305, "array required");
    return index < size() ? (*data_.array)[index] : nullValue();
}
template<bool O> BasicJson<O>& BasicJson<O>::at(std::string_view key) {
    return const_cast<BasicJson&>(std::as_const(*this).at(key));
}
template<bool O> const BasicJson<O>& BasicJson<O>::at(std::string_view key) const {
    if (!is_object()) throw type_error(304, "object required");
    const auto it = objectFind(key);
    if (it == data_.object->end()) throw out_of_range(403, "key not found");
    return it->second;
}
template<bool O> BasicJson<O>& BasicJson<O>::at(std::size_t index) {
    return const_cast<BasicJson&>(std::as_const(*this).at(index));
}
template<bool O> const BasicJson<O>& BasicJson<O>::at(std::size_t index) const {
    if (!is_array()) throw type_error(304, "array required");
    if (index >= size()) throw out_of_range(401, "array index out of range");
    return (*data_.array)[index];
}
template<bool O> std::size_t BasicJson<O>::erase(std::string_view key) {
    if (!is_object()) throw type_error(307, "object required");
    const auto it = objectFind(key);
    if (it == data_.object->end()) return 0;
    data_.object->erase(it); return 1;
}
template<bool O> void BasicJson<O>::update(const BasicJson& other) {
    requireObject(312);
    if (!other.is_object()) throw type_error(312, "object required");
    if (this == &other) return;
    for (const auto& [key, value] : *other.data_.object) (*this)[key] = value;
}
template<bool O> bool BasicJson<O>::operator==(const BasicJson& other) const {
    if (is_discarded() || other.is_discarded()) return false;
    if (is_number() && other.is_number()) {
        if (is_number_float() || other.is_number_float()) return get<double>() == other.template get<double>();
        if (is_number_unsigned() && other.is_number_unsigned()) return data_.unsigned_integer == other.data_.unsigned_integer;
        if (!is_number_unsigned() && !other.is_number_unsigned()) return data_.integer == other.data_.integer;
        const auto& signedValue = is_number_unsigned() ? other : *this;
        const auto& unsignedValue = is_number_unsigned() ? *this : other;
        return std::cmp_equal(signedValue.data_.integer, unsignedValue.data_.unsigned_integer);
    }
    if (kind_ != other.kind_) return false;
    switch (kind_) {
    case Kind::null: return true;
    case Kind::object: return *data_.object == *other.data_.object;
    case Kind::array: return *data_.array == *other.data_.array;
    case Kind::string: return *data_.string == *other.data_.string;
    case Kind::boolean: return data_.boolean == other.data_.boolean;
    default: return false;
    }
}
template<bool O> std::partial_ordering BasicJson<O>::operator<=>(const BasicJson& other) const {
    if (is_discarded() || other.is_discarded()) return std::partial_ordering::unordered;
    if (is_number() && other.is_number()) {
        if (is_number_float() || other.is_number_float()) return get<double>() <=> other.template get<double>();
        if (is_number_unsigned() && other.is_number_unsigned()) return data_.unsigned_integer <=> other.data_.unsigned_integer;
        if (is_number_unsigned() && other.data_.integer < 0) return std::partial_ordering::greater;
        if (other.is_number_unsigned() && data_.integer < 0) return std::partial_ordering::less;
        if (is_number_unsigned() || other.is_number_unsigned()) return get<std::uint64_t>() <=> other.template get<std::uint64_t>();
        return data_.integer <=> other.data_.integer;
    }
    if (kind_ != other.kind_) {
        const auto rank = [](const BasicJson& value) {
            if (value.is_null()) return 0;
            if (value.is_boolean()) return 1;
            if (value.is_number()) return 2;
            if (value.is_object()) return 3;
            if (value.is_array()) return 4;
            return 5;
        };
        return rank(*this) <=> rank(other);
    }
    switch (kind_) {
    case Kind::null: return std::partial_ordering::equivalent;
    case Kind::object: return *data_.object <=> *other.data_.object;
    case Kind::array: return *data_.array <=> *other.data_.array;
    case Kind::string: return *data_.string <=> *other.data_.string;
    case Kind::boolean: return data_.boolean <=> other.data_.boolean;
    default: return std::partial_ordering::unordered;
    }
}

namespace {
struct Codepoint { std::uint32_t value; std::size_t length; bool valid; };
Codepoint decode(std::string_view text, std::size_t offset) {
    const auto lead = static_cast<unsigned char>(text[offset]);
    if (lead < 0x80) return {lead, 1, true};
    unsigned count = 0;
    std::uint32_t value = 0;
    if (lead >= 0xc2 && lead <= 0xdf) { count = 2; value = lead & 0x1f; }
    else if (lead >= 0xe0 && lead <= 0xef) { count = 3; value = lead & 0xf; }
    else if (lead >= 0xf0 && lead <= 0xf4) { count = 4; value = lead & 7; }
    else return {0, 1, false};
    for (unsigned i = 1; i < count; ++i) {
        if (offset + i == text.size()) return {0, i, false};
        const auto byte = static_cast<unsigned char>(text[offset + i]);
        if (byte < 0x80 || byte > 0xbf || (i == 1 &&
            ((lead == 0xe0 && byte < 0xa0) || (lead == 0xed && byte >= 0xa0) ||
             (lead == 0xf0 && byte < 0x90) || (lead == 0xf4 && byte >= 0x90)))) return {0, i, false};
        value = (value << 6) | (byte & 0x3f);
    }
    return {value, count, true};
}
void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) out.push_back(static_cast<char>(cp));
    else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (cp >> 6))); out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (cp >> 12))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (cp >> 18))); out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f))); out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
}
void appendHex(std::string& out, std::uint32_t cp) {
    constexpr char digits[] = "0123456789abcdef";
    out += "\\u";
    for (int shift = 12; shift >= 0; shift -= 4) out.push_back(digits[(cp >> shift) & 15]);
}
void quote(std::string& out, std::string_view text, bool ascii, int handler) {
    out.push_back('"');
    for (std::size_t pos = 0; pos < text.size();) {
        const auto cp = decode(text, pos);
        if (!cp.valid) {
            if (handler == 0) throw json_detail::type_error(316, "invalid UTF-8");
            if (handler == 1) { if (ascii) appendHex(out, 0xfffd); else appendUtf8(out, 0xfffd); }
        } else {
            switch (cp.value) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (cp.value < 0x20) appendHex(out, cp.value);
                else if (ascii && cp.value >= 0x7f) {
                    if (cp.value <= 0xffff) appendHex(out, cp.value);
                    else { appendHex(out, 0xd800 + ((cp.value - 0x10000) >> 10)); appendHex(out, 0xdc00 + ((cp.value - 0x10000) & 0x3ff)); }
                } else out.append(text.substr(pos, cp.length));
                break;
            }
        }
        pos += cp.length;
    }
    out.push_back('"');
}
template<class T> void appendNumber(std::string& out, T value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.append(buffer, result.ptr);
}
void appendDouble(std::string& out, double value) {
    if (!std::isfinite(value)) { out += "null"; return; }
    if (value == 0) { out += std::signbit(value) ? "-0.0" : "0.0"; return; }
    if (value < 0) { out.push_back('-'); value = -value; }
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general);
    const std::string_view raw(buffer, static_cast<std::size_t>(result.ptr - buffer));
    const auto e = raw.find('e');
    const auto mantissa = raw.substr(0, e);
    int exponent = 0;
    if (e != std::string_view::npos) {
        auto exp = raw.substr(e + 1);
        if (exp.front() == '+') exp.remove_prefix(1);
        std::from_chars(exp.data(), exp.data() + exp.size(), exponent);
    }
    std::string digits;
    int decimal = static_cast<int>(mantissa.find('.'));
    if (decimal < 0) decimal = static_cast<int>(mantissa.size());
    for (char c : mantissa) if (c != '.') digits.push_back(c);
    decimal += exponent;
    const auto first = digits.find_first_not_of('0');
    decimal -= static_cast<int>(first);
    digits.erase(0, first);
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    if (-4 < decimal && decimal <= 15) {
        if (decimal <= 0) { out += "0."; out.append(static_cast<std::size_t>(-decimal), '0'); out += digits; }
        else if (static_cast<std::size_t>(decimal) >= digits.size()) {
            out += digits; out.append(static_cast<std::size_t>(decimal) - digits.size(), '0'); out += ".0";
        } else {
            out.append(digits, 0, static_cast<std::size_t>(decimal)); out.push_back('.');
            out.append(digits, static_cast<std::size_t>(decimal), std::string::npos);
        }
    } else {
        out.push_back(digits.front());
        if (digits.size() > 1) { out.push_back('.'); out.append(digits, 1, std::string::npos); }
        const int power = decimal - 1;
        out += power < 0 ? "e-" : "e+";
        const auto magnitude = power < 0 ? -power : power;
        if (magnitude < 10) out.push_back('0');
        appendNumber(out, magnitude);
    }
}

template<class J> void write(std::string& out, const J& value, int indent, char indentChar, bool ascii, int handler, std::size_t depth) {
    if (value.is_object() || value.is_array()) {
        const bool object = value.is_object();
        out.push_back(object ? '{' : '[');
        if (!value.empty()) {
            bool first = true;
            for (auto it = value.begin(); it != value.end(); ++it) {
                if (!first) out.push_back(',');
                first = false;
                if (indent >= 0) { out.push_back('\n'); out.append((depth + 1) * static_cast<std::size_t>(indent), indentChar); }
                if (object) { quote(out, it.key(), ascii, handler); out += indent >= 0 ? ": " : ":"; }
                write(out, *it, indent, indentChar, ascii, handler, depth + 1);
            }
            if (indent >= 0) { out.push_back('\n'); out.append(depth * static_cast<std::size_t>(indent), indentChar); }
        }
        out.push_back(object ? '}' : ']');
    } else if (value.is_string()) quote(out, value.template get_ref<const std::string&>(), ascii, handler);
    else if (value.is_boolean()) out += value.template get<bool>() ? "true" : "false";
    else if (value.is_number_float()) appendDouble(out, value.template get<double>());
    else if (value.is_number_unsigned()) appendNumber(out, value.template get<std::uint64_t>());
    else if (value.is_number_integer()) appendNumber(out, value.template get<std::int64_t>());
    else out += value.is_discarded() ? "<discarded>" : "null";
}

template<class J> class Parser {
    std::string_view text_;
    std::size_t pos_ = 0;
    bool comments_;
    [[noreturn]] void fail() const { throw json_detail::parse_error(101, "invalid input at byte " + std::to_string(pos_ + 1)); }
    bool take(char c) { if (pos_ < text_.size() && text_[pos_] == c) { ++pos_; return true; } return false; }
    char next() { if (pos_ == text_.size()) fail(); return text_[pos_++]; }
    void space() {
        for (;;) {
            while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' || text_[pos_] == '\r')) ++pos_;
            if (!comments_ || pos_ + 1 >= text_.size() || text_[pos_] != '/') return;
            const char kind = text_[pos_ + 1];
            if (kind == '/') { pos_ += 2; while (pos_ < text_.size() && text_[pos_] != '\n' && text_[pos_] != '\r') ++pos_; }
            else if (kind == '*') {
                pos_ += 2;
                while (pos_ + 1 < text_.size() && !(text_[pos_] == '*' && text_[pos_ + 1] == '/')) ++pos_;
                if (pos_ + 1 >= text_.size()) fail();
                pos_ += 2;
            } else return;
        }
    }
    std::uint32_t hex() {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = next();
            value <<= 4;
            if (c >= '0' && c <= '9') value |= c - '0';
            else if (c >= 'a' && c <= 'f') value |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') value |= c - 'A' + 10;
            else fail();
        }
        return value;
    }
    std::string string() {
        if (!take('"')) fail();
        std::string value;
        while (pos_ < text_.size()) {
            const auto start = pos_;
            const auto c = static_cast<unsigned char>(next());
            if (c == '"') return value;
            if (c < 0x20) fail();
            if (c == '\\') {
                switch (next()) {
                case '"': value.push_back('"'); break;
                case '\\': value.push_back('\\'); break;
                case '/': value.push_back('/'); break;
                case 'b': value.push_back('\b'); break;
                case 'f': value.push_back('\f'); break;
                case 'n': value.push_back('\n'); break;
                case 'r': value.push_back('\r'); break;
                case 't': value.push_back('\t'); break;
                case 'u': {
                    auto cp = hex();
                    if (cp >= 0xd800 && cp <= 0xdbff) {
                        if (next() != '\\' || next() != 'u') fail();
                        const auto low = hex();
                        if (low < 0xdc00 || low > 0xdfff) fail();
                        cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
                    } else if (cp >= 0xdc00 && cp <= 0xdfff) fail();
                    appendUtf8(value, cp); break;
                }
                default: fail();
                }
            } else if (c >= 0x80) {
                const auto cp = decode(text_, start);
                if (!cp.valid) fail();
                value.append(text_.substr(start, cp.length)); pos_ = start + cp.length;
            } else value.push_back(static_cast<char>(c));
        }
        fail();
    }
    J number() {
        const auto start = pos_;
        const bool negative = take('-');
        const auto digit = [this]() { return pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9'; };
        if (take('0')) { if (digit()) fail(); }
        else { if (!digit()) fail(); while (digit()) ++pos_; }
        bool floating = false;
        if (take('.')) { floating = true; if (!digit()) fail(); while (digit()) ++pos_; }
        if (take('e') || take('E')) {
            floating = true;
            if (!take('+')) take('-');
            if (!digit()) fail();
            while (digit()) ++pos_;
        }
        const char* first = text_.data() + start;
        const char* last = text_.data() + pos_;
        if (!floating) {
            if (negative) { std::int64_t value; if (std::from_chars(first, last, value).ec == std::errc{}) return J(value); }
            else { std::uint64_t value; if (std::from_chars(first, last, value).ec == std::errc{}) return J(value); }
        }
        double value = 0;
        const auto result = std::from_chars(first, last, value, std::chars_format::general);
        if (result.ec == std::errc::result_out_of_range) {
            struct Locale { _locale_t value = _create_locale(LC_NUMERIC, "C"); ~Locale() { _free_locale(value); } };
            static const Locale locale;
            const std::string token(first, last);
            value = _strtod_l(token.c_str(), nullptr, locale.value);
            if (!std::isfinite(value)) fail();
        } else if (result.ec != std::errc{} || result.ptr != last) fail();
        return J(value);
    }
    J value(unsigned depth) {
        space();
        if (pos_ == text_.size()) fail();
        if (text_[pos_] == '{' || text_[pos_] == '[') {
            if (depth >= 512) fail();
            const bool object = take('{');
            if (!object) ++pos_;
            J result = object ? J::object() : J::array();
            const char close = object ? '}' : ']';
            space(); if (take(close)) return result;
            for (;;) {
                if (object) {
                    space(); const auto key = string(); space(); if (!take(':')) fail();
                    result[key] = value(depth + 1);
                } else result.push_back(value(depth + 1));
                space(); if (take(close)) return result;
                if (!take(',')) fail();
            }
        }
        if (text_[pos_] == '"') return J(string());
        for (const auto literal : {std::string_view("null"), std::string_view("true"), std::string_view("false")}) {
            if (text_.substr(pos_, literal.size()) == literal) {
                pos_ += literal.size();
                if (literal == "null") return J();
                return J(literal == "true");
            }
        }
        if (text_[pos_] == '-' || (text_[pos_] >= '0' && text_[pos_] <= '9')) return number();
        fail();
    }
public:
    Parser(std::string_view text, bool comments) : text_(text), comments_(comments) {}
    J run() {
        if (text_.starts_with("\xef\xbb\xbf")) pos_ = 3;
        auto result = value(0); space();
        if (pos_ != text_.size()) fail();
        return result;
    }
};
}
template<bool O> std::string BasicJson<O>::dump(int indent, char indentChar, bool ascii, error_handler_t handler) const {
    std::string out;
    out.reserve(256);
    write(out, *this, indent, indentChar, ascii, static_cast<int>(handler), 0);
    return out;
}
template<bool O> BasicJson<O> BasicJson<O>::parse(std::string_view text, std::nullptr_t, bool exceptions, bool comments) {
    try { return Parser<BasicJson>(text, comments).run(); }
    catch (const parse_error&) {
        if (exceptions) throw;
        BasicJson result; result.kind_ = Kind::discarded; return result;
    }
}
template class BasicJson<false>;
template class BasicJson<true>;
static_assert(sizeof(Json) >= 16 && sizeof(Json) <= 24);
}
