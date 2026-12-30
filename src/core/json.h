// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A small strict JSON reader for text that nobody has checked, and a writer.
// Everything has a limit: depth, the number of values, the members of one object.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace core::json {

struct Limits {
    size_t depth = 16;
    size_t values = 8192;
    size_t members = 256;
};

class Value {
public:
    enum class Type { Null, Boolean, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string string;
    std::vector<Value> items;        // of an array, or the values of an object
    std::vector<std::string> names;  // of an object: names[i] belongs to items[i]
    std::string_view raw;            // the piece of the text this value was read from

    bool is(Type wanted) const noexcept { return type == wanted; }

    // The member of an object, or nullptr.
    const Value* find(std::string_view name) const noexcept;

    // The number when it is a whole one from 0 to `most`.
    bool whole(uint64_t most, uint64_t& result) const noexcept;
};

// Reads exactly one value with nothing but white space around it. The text must be
// UTF-8. Two members of one object with the same name are refused.
// `raw` in the result points into `text`.
bool parse(std::string_view text, Value& result, const Limits& limits = {});

// A string with its quotation marks. The text should be UTF-8; what is not, becomes "?".
std::string quoted(std::string_view text);

// Writes one object member by member.
class Writer {
public:
    Writer& text(std::string_view name, std::string_view value);
    Writer& whole(std::string_view name, uint64_t value);
    Writer& real(std::string_view name, double value);
    Writer& raw(std::string_view name, std::string_view json);
    std::string done();

private:
    void name(std::string_view name);
    std::string out_ = "{";
};

// Without an exponent, and without a point when the number is a whole one.
std::string number(double value);

}  // namespace core::json
