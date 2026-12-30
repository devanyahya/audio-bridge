// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/json.h"

#include <charconv>
#include <cmath>
#include <system_error>
#include <utility>

#include "core/text.h"

namespace core::json {

const Value* Value::find(std::string_view name) const noexcept {
    if (type != Type::Object) return nullptr;
    for (size_t i = 0; i < names.size() && i < items.size(); ++i) {
        if (names[i] == name) return &items[i];
    }
    return nullptr;
}

bool Value::whole(uint64_t most, uint64_t& result) const noexcept {
    // Up to 2^53 a double holds every whole number.
    constexpr double kExact = 9007199254740992.0;
    if (type != Type::Number) return false;
    if (!(number >= 0) || number > kExact || number != std::floor(number)) return false;
    const auto value = static_cast<uint64_t>(number);
    if (value > most) return false;
    result = value;
    return true;
}

namespace {

class Parser {
public:
    Parser(std::string_view text, const Limits& limits) : text_(text), limits_(limits) {}

    bool all(Value& result) {
        space();
        if (!value(result, 1)) return false;
        space();
        return at_ == text_.size();
    }

private:
    bool end() const { return at_ >= text_.size(); }
    char peek() const { return end() ? '\0' : text_[at_]; }

    void space() {
        while (!end()) {
            const char c = text_[at_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return;
            ++at_;
        }
    }

    bool take(char wanted) {
        if (end() || text_[at_] != wanted) return false;
        ++at_;
        return true;
    }

    bool word(std::string_view wanted) {
        if (text_.substr(at_, wanted.size()) != wanted) return false;
        at_ += wanted.size();
        return true;
    }

    bool value(Value& result, size_t depth) {
        if (depth > limits_.depth || ++values_ > limits_.values) return false;
        const size_t start = at_;
        bool good = false;
        switch (peek()) {
            case '{':
                result.type = Value::Type::Object;
                good = object(result, depth);
                break;
            case '[':
                result.type = Value::Type::Array;
                good = array(result, depth);
                break;
            case '"':
                result.type = Value::Type::String;
                good = string(result.string);
                break;
            case 't':
                result.type = Value::Type::Boolean;
                result.boolean = true;
                good = word("true");
                break;
            case 'f':
                result.type = Value::Type::Boolean;
                good = word("false");
                break;
            case 'n':
                good = word("null");
                break;
            default:
                result.type = Value::Type::Number;
                good = number(result.number);
                break;
        }
        if (good) result.raw = text_.substr(start, at_ - start);
        return good;
    }

    bool object(Value& result, size_t depth) {
        take('{');
        space();
        if (take('}')) return true;
        for (;;) {
            if (result.names.size() >= limits_.members) return false;
            std::string name;
            if (peek() != '"' || !string(name)) return false;
            for (const std::string& known : result.names) {
                if (known == name) return false;
            }
            space();
            if (!take(':')) return false;
            space();
            Value member;
            if (!value(member, depth + 1)) return false;
            result.names.push_back(std::move(name));
            result.items.push_back(std::move(member));
            space();
            if (take('}')) return true;
            if (!take(',')) return false;
            space();
        }
    }

    bool array(Value& result, size_t depth) {
        take('[');
        space();
        if (take(']')) return true;
        for (;;) {
            Value item;
            if (!value(item, depth + 1)) return false;
            result.items.push_back(std::move(item));
            space();
            if (take(']')) return true;
            if (!take(',')) return false;
            space();
        }
    }

    bool four(uint32_t& code) {
        code = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = peek();
            uint32_t digit = 0;
            if (c >= '0' && c <= '9') {
                digit = static_cast<uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = static_cast<uint32_t>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                digit = static_cast<uint32_t>(c - 'A' + 10);
            } else {
                return false;
            }
            code = code << 4 | digit;
            ++at_;
        }
        return true;
    }

    static void append(std::string& out, uint32_t code) {
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | code >> 6);
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | code >> 12);
            out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | code >> 18);
            out += static_cast<char>(0x80 | (code >> 12 & 0x3F));
            out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        }
    }

    bool escaped(std::string& out) {
        if (end()) return false;
        const char c = text_[at_++];
        switch (c) {
            case '"': out += '"'; return true;
            case '\\': out += '\\'; return true;
            case '/': out += '/'; return true;
            case 'b': out += '\b'; return true;
            case 'f': out += '\f'; return true;
            case 'n': out += '\n'; return true;
            case 'r': out += '\r'; return true;
            case 't': out += '\t'; return true;
            case 'u': break;
            default: return false;
        }
        uint32_t code = 0;
        if (!four(code)) return false;
        if (code >= 0xDC00 && code <= 0xDFFF) return false;  // the second half without the first
        if (code >= 0xD800 && code <= 0xDBFF) {
            uint32_t low = 0;
            if (!take('\\') || !take('u') || !four(low)) return false;
            if (low < 0xDC00 || low > 0xDFFF) return false;
            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
        }
        append(out, code);
        return true;
    }

    bool string(std::string& out) {
        take('"');
        for (;;) {
            if (end()) return false;
            const char c = text_[at_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c == '\\') {
                if (!escaped(out)) return false;
            } else {
                out += c;
            }
        }
    }

    bool digits() {
        const size_t start = at_;
        while (peek() >= '0' && peek() <= '9') ++at_;
        return at_ > start;
    }

    bool number(double& out) {
        const size_t start = at_;
        take('-');
        if (take('0')) {
            if (peek() >= '0' && peek() <= '9') return false;
        } else if (!digits()) {
            return false;
        }
        if (take('.') && !digits()) return false;
        if (peek() == 'e' || peek() == 'E') {
            ++at_;
            if (peek() == '+' || peek() == '-') ++at_;
            if (!digits()) return false;
        }
        const std::from_chars_result read = std::from_chars(text_.data() + start, text_.data() + at_, out);
        // Written correctly but too large or too small for a double: no whole number either way.
        if (read.ec == std::errc::result_out_of_range) out = HUGE_VAL;
        return true;
    }

    std::string_view text_;
    Limits limits_;
    size_t at_ = 0;
    size_t values_ = 0;
};

}  // namespace

bool parse(std::string_view text, Value& result, const Limits& limits) {
    result = Value();
    if (!validUtf8(text)) return false;
    return Parser(text, limits).all(result);
}

std::string quoted(std::string_view text) {
    static constexpr char kDigits[] = "0123456789abcdef";
    const bool good = validUtf8(text);
    std::string out;
    out.reserve(text.size() + 2);
    out += '"';
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < 0x20) {
            out += "\\u00";
            out += kDigits[byte >> 4];
            out += kDigits[byte & 15];
        } else if (byte >= 0x80 && !good) {
            out += '?';
        } else {
            out += c;
        }
    }
    out += '"';
    return out;
}

std::string number(double value) {
    if (!std::isfinite(value)) return "0";
    char text[400] = {};  // the longest double without an exponent has 309 digits before the point
    const std::to_chars_result written =
        std::to_chars(text, text + sizeof text, value, std::chars_format::fixed);
    if (written.ec != std::errc()) return "0";
    return std::string(text, written.ptr);
}

void Writer::name(std::string_view name) {
    if (out_.size() > 1) out_ += ',';
    out_ += quoted(name);
    out_ += ':';
}

Writer& Writer::text(std::string_view member, std::string_view value) {
    name(member);
    out_ += quoted(value);
    return *this;
}

Writer& Writer::whole(std::string_view member, uint64_t value) {
    name(member);
    out_ += std::to_string(value);
    return *this;
}

Writer& Writer::real(std::string_view member, double value) {
    name(member);
    out_ += number(value);
    return *this;
}

Writer& Writer::raw(std::string_view member, std::string_view json) {
    name(member);
    out_ += json;
    return *this;
}

std::string Writer::done() {
    out_ += '}';
    return std::move(out_);
}

}  // namespace core::json
