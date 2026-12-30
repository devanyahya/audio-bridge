// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include <string>

#include "check.h"
#include "core/json.h"
#include "core/text.h"

using core::json::Limits;
using core::json::parse;
using core::json::Value;

namespace {
bool good(std::string_view text) {
    Value value;
    return parse(text, value);
}
std::string stringOf(std::string_view text) {
    Value value;
    return parse(text, value) && value.is(Value::Type::String) ? value.string : "(none)";
}
}  // namespace

TEST(json_reads_what_is_right) {
    Value value;
    REQUIRE(parse(R"( { "a" : [ 1 , -2.5e1, true, false, null ], "b" : { "c" : "d" } } )", value));
    const Value* a = value.find("a");
    REQUIRE(a && a->items.size() == 5);
    CHECK(a->items[0].number == 1);
    CHECK(a->items[1].number == -25);
    CHECK(a->items[2].is(Value::Type::Boolean) && a->items[2].boolean);
    CHECK(a->items[3].is(Value::Type::Boolean) && !a->items[3].boolean);
    CHECK(a->items[4].is(Value::Type::Null));
    CHECK(a->items[1].raw == "-2.5e1");
    const Value* b = value.find("b");
    REQUIRE(b && b->find("c"));
    CHECK(b->find("c")->string == "d");
    CHECK(b->raw == R"({ "c" : "d" })");
    CHECK(!value.find("x") && !a->find("a"));
    CHECK(good("{}") && good("[]") && good("0") && good("-0") && good("\"\"") && good("0.5") && good("1E+2"));
}

TEST(json_reads_strings) {
    CHECK(stringOf(R"("\"\\\/\b\f\n\r\t")") == "\"\\/\b\f\n\r\t");
    CHECK(stringOf(R"("\u0041\u00e9\u20AC")") == "A\xC3\xA9\xE2\x82\xAC");
    CHECK(stringOf(R"("\ud83c\udfb5")") == "\xF0\x9F\x8E\xB5");
    CHECK(stringOf("\"\xE3\x82\xAA\"") == "\xE3\x82\xAA");
    CHECK(stringOf(R"("a\u0000b")") == std::string("a\0b", 3));
}

TEST(json_refuses_what_is_wrong) {
    for (const char* text :
         {"", " ", "{", "}", "[", "]", "[1", "[1,", "[1,]", "[,1]", "{\"a\"}", "{\"a\":}", "{\"a\":1,}", "{a:1}",
          "{'a':1}", "{\"a\":1 \"b\":2}", "{\"a\":1}x", "{}{}", "tru", "True", "nul", "NaN", "Infinity", "+1", "01",
          "-", "1.", ".5", "1e", "1e+", "0x10", "1 2", "\"", "\"a", "\"\\\"", "\"\\x\"", "\"\\u12\"", "\"\\u12g4\"",
          "\"\\ud800\"", "\"\\ud800x\"", "\"\\ud800\\u0041\"", "\"\\udc00\"", "\"a\nb\"", "\"a\tb\"", "/**/1", "[1]]",
          "{\"a\":1,\"a\":2}"}) {
        if (good(text)) std::printf("    taken: %s\n", text);
        CHECK(!good(text));
    }
    CHECK(!good(std::string_view("{}\0", 3)));
    CHECK(!good("\xEF\xBB\xBF{}"));
}

TEST(json_refuses_broken_utf8) {
    for (const char* text : {"\"\x80\"", "\"\xC3\"", "\"\xC0\xAF\"", "\"\xE0\x80\xAF\"", "\"\xED\xA0\x80\"",
                             "\"\xF4\x90\x80\x80\"", "\"\xF8\x88\x80\x80\x80\"", "\"\xFF\"", "\"\xE2\x82\""}) {
        CHECK(!good(text));
    }
    CHECK(core::validUtf8("plain") && core::validUtf8("\xF4\x8F\xBF\xBF"));
}

TEST(json_keeps_its_limits) {
    const auto nested = [](size_t depth) { return std::string(depth, '[') + std::string(depth, ']'); };
    CHECK(good(nested(16)));
    CHECK(!good(nested(17)));
    CHECK(!good(nested(60'000)));
    CHECK(!good(std::string(60'000, '[')));

    std::string many = "[0";
    for (int i = 0; i < 9000; ++i) many += ",0";
    CHECK(!good(many + "]"));

    std::string wideObject = "{\"m\":0";
    for (int i = 0; i < 300; ++i) wideObject += ",\"m" + std::to_string(i) + "\":0";
    CHECK(!good(wideObject + "}"));

    Value value;
    CHECK(!parse("[1,2,3]", value, Limits{4, 3, 4}));
    CHECK(parse("[1,2]", value, Limits{4, 3, 4}));
}

TEST(json_whole_numbers) {
    const auto whole = [](std::string_view text, uint64_t most) {
        Value value;
        uint64_t result = 0;
        return parse(text, value) && value.whole(most, result) ? static_cast<int64_t>(result) : -1;
    };
    CHECK(whole("0", 10) == 0);
    CHECK(whole("10", 10) == 10);
    CHECK(whole("1e1", 10) == 10);
    CHECK(whole("11", 10) == -1);
    CHECK(whole("-1", 10) == -1);
    CHECK(whole("1.5", 10) == -1);
    CHECK(whole("\"1\"", 10) == -1);
    CHECK(whole("1e999", ~0ull) == -1);
    CHECK(whole("-1e999", ~0ull) == -1);
    CHECK(whole("99999999999999999999999999", ~0ull) == -1);
}

TEST(json_writes) {
    CHECK(core::json::quoted("a\"b\\c\n\x01") == R"("a\"b\\c\u000a\u0001")");
    CHECK(core::json::quoted("\xC3\xA9") == "\"\xC3\xA9\"");
    CHECK(core::json::quoted("x\xFFy") == "\"x?y\"");
    CHECK(core::json::number(48000) == "48000");
    CHECK(core::json::number(100000) == "100000");
    CHECK(core::json::number(44099.5) == "44099.5");
    CHECK(core::json::Writer().text("a", "b").whole("n", 5).real("r", 0.5).raw("x", "[]").done() ==
          R"({"a":"b","n":5,"r":0.5,"x":[]})");
    CHECK(core::json::Writer().done() == "{}");
}
