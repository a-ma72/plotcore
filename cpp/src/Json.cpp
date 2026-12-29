// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#include "Json.hpp"

#include "Numbers.hpp"
#include "plotcore/Format.hpp"

#include <charconv>
#include <cmath>
#include <unordered_map>

namespace plotcore::json {
namespace {

void escape(const std::string& text, std::string& out)
{
    out.push_back('"');
    for (const char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                static const char* const hex = "0123456789abcdef";
                out += "\\u00";
                out.push_back(hex[(c >> 4) & 0xF]);
                out.push_back(hex[c & 0xF]);
            }
            else {
                out.push_back(c);
            }
        }
    }
    out.push_back('"');
}

void writeInto(const Value& value, std::string& out)
{
    switch (value.kind) {
    case Value::Kind::Null:
        out += "null";
        return;
    case Value::Kind::Bool:
        out += value.boolean ? "true" : "false";
        return;
    case Value::Kind::Number:
        out += std::isfinite(value.number) ? numberText(value.number) : "null";
        return;
    case Value::Kind::String:
        escape(value.text, out);
        return;
    case Value::Kind::Array:
        out.push_back('[');
        for (std::size_t i = 0; i < value.items.size(); ++i) {
            if (i > 0) {
                out.push_back(',');
            }
            writeInto(value.items[i], out);
        }
        out.push_back(']');
        return;
    case Value::Kind::Object:
        out.push_back('{');
        for (std::size_t i = 0; i < value.members.size(); ++i) {
            if (i > 0) {
                out.push_back(',');
            }
            escape(value.members[i].key, out);
            out.push_back(':');
            writeInto(value.members[i].value, out);
        }
        out.push_back('}');
        return;
    }
}

class Reader
{
public:
    explicit Reader(std::string_view text) : text_(text) {}

    std::optional<Value> document()
    {
        std::optional<Value> value = read();
        space();
        if (!value.has_value() || at_ != text_.size()) {
            return std::nullopt;
        }
        return value;
    }

private:
    void space()
    {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\n' ||
                                      text_[at_] == '\r' || text_[at_] == '\t')) {
            ++at_;
        }
    }

    bool literal(std::string_view word)
    {
        if (text_.substr(at_, word.size()) != word) {
            return false;
        }
        at_ += word.size();
        return true;
    }

    /// The four hexadecimal digits after a \\u.
    std::optional<unsigned> codeUnit()
    {
        const std::string_view digits = text_.substr(at_, 4);
        unsigned code = 0;
        const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), code, 16);
        if (digits.size() != 4 || parsed.ptr != digits.data() + 4) {
            return std::nullopt;
        }
        at_ += 4;
        return code;
    }

    std::optional<std::string> string()
    {
        if (at_ >= text_.size() || text_[at_] != '"') {
            return std::nullopt;
        }
        ++at_;
        std::string out;
        while (at_ < text_.size()) {
            const char c = text_[at_++];
            if (c == '"') {
                return out;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (at_ >= text_.size()) {
                return std::nullopt;
            }
            const char e = text_[at_++];
            switch (e) {
            case '"':
            case '\\':
            case '/':
                out.push_back(e);
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                std::optional<unsigned> unit = codeUnit();
                if (!unit.has_value()) {
                    return std::nullopt;
                }
                unsigned code = *unit;
                if (code >= 0xD800 && code < 0xE000) {
                    // Half of a pair. With its other half it is one character
                    // past the first 65536, and without it is none: UTF-8 has
                    // no half of one, and what reads it would refuse all of it.
                    const std::size_t after = at_;
                    unit = code < 0xDC00 && literal("\\u") ? codeUnit() : std::nullopt;
                    if (unit.has_value() && *unit >= 0xDC00 && *unit < 0xE000) {
                        code = 0x10000 + ((code - 0xD800) << 10) + (*unit - 0xDC00);
                    }
                    else {
                        at_ = after;
                        code = 0xFFFD;
                    }
                }
                if (code < 0x80) {
                    out.push_back(static_cast<char>(code));
                }
                else if (code < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                }
                else if (code < 0x10000) {
                    out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                }
                else {
                    out.push_back(static_cast<char>(0xF0 | (code >> 18)));
                    out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                }
                break;
            }
            default:
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    /// How deep a document may be nested. A saved view is four levels, and one
    /// of a hundred thousand brackets would be read off the end of the stack.
    static constexpr int kDeepest = 64;

    std::optional<Value> read(int depth = 0)
    {
        if (depth > kDeepest) {
            return std::nullopt;
        }
        space();
        if (at_ >= text_.size()) {
            return std::nullopt;
        }
        const char c = text_[at_];
        if (c == '{') {
            ++at_;
            Value object = Value::object();
            // Where each key is: asked of the members one by one, a document of
            // a hundred thousand keys is minutes of asking.
            std::unordered_map<std::string, std::size_t> places;
            space();
            if (at_ < text_.size() && text_[at_] == '}') {
                ++at_;
                return object;
            }
            for (;;) {
                space();
                std::optional<std::string> key = string();
                space();
                if (!key.has_value() || at_ >= text_.size() || text_[at_] != ':') {
                    return std::nullopt;
                }
                ++at_;
                std::optional<Value> member = read(depth + 1);
                if (!member.has_value()) {
                    return std::nullopt;
                }
                const auto [place, fresh] = places.try_emplace(*key, object.members.size());
                if (fresh) {
                    object.members.push_back(Member{std::move(*key), std::move(*member)});
                }
                else {
                    object.members[place->second].value = std::move(*member);
                }
                space();
                if (at_ < text_.size() && text_[at_] == ',') {
                    ++at_;
                    continue;
                }
                if (at_ < text_.size() && text_[at_] == '}') {
                    ++at_;
                    return object;
                }
                return std::nullopt;
            }
        }
        if (c == '[') {
            ++at_;
            Value array = Value::array();
            space();
            if (at_ < text_.size() && text_[at_] == ']') {
                ++at_;
                return array;
            }
            for (;;) {
                std::optional<Value> item = read(depth + 1);
                if (!item.has_value()) {
                    return std::nullopt;
                }
                array.items.push_back(std::move(*item));
                space();
                if (at_ < text_.size() && text_[at_] == ',') {
                    ++at_;
                    continue;
                }
                if (at_ < text_.size() && text_[at_] == ']') {
                    ++at_;
                    return array;
                }
                return std::nullopt;
            }
        }
        if (c == '"') {
            std::optional<std::string> text = string();
            if (!text.has_value()) {
                return std::nullopt;
            }
            return Value::of(std::move(*text));
        }
        if (literal("true")) {
            return Value::of(true);
        }
        if (literal("false")) {
            return Value::of(false);
        }
        if (literal("null")) {
            return Value{};
        }
        double number = 0.0;
        std::size_t used = 0;
        // A number begins as one: "nan" and "inf" are none in JSON, whatever
        // the reader below makes of them.
        if (!(c == '-' || (c >= '0' && c <= '9')) ||
            numbers::parseDouble(text_.substr(at_), number, used) != numbers::Read::Number ||
            !std::isfinite(number)) {
            return std::nullopt;
        }
        at_ += used;
        return Value::of(number);
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

} // namespace

Value Value::of(bool value)
{
    Value v;
    v.kind = Kind::Bool;
    v.boolean = value;
    return v;
}

Value Value::of(double value)
{
    Value v;
    v.kind = Kind::Number;
    v.number = value;
    return v;
}

Value Value::of(std::string value)
{
    Value v;
    v.kind = Kind::String;
    v.text = std::move(value);
    return v;
}

Value Value::array()
{
    Value v;
    v.kind = Kind::Array;
    return v;
}

Value Value::object()
{
    Value v;
    v.kind = Kind::Object;
    return v;
}

Value& Value::set(std::string key, Value value)
{
    for (auto& member : members) {
        if (member.key == key) {
            member.value = std::move(value);
            return *this;
        }
    }
    members.push_back(Member{std::move(key), std::move(value)});
    return *this;
}

const Value* Value::find(std::string_view key) const
{
    for (const auto& member : members) {
        if (member.key == key) {
            return &member.value;
        }
    }
    return nullptr;
}

double Value::numberOr(std::string_view key, double fallback) const
{
    const Value* found = find(key);
    return found != nullptr && found->kind == Kind::Number ? found->number : fallback;
}

bool Value::boolOr(std::string_view key, bool fallback) const
{
    const Value* found = find(key);
    return found != nullptr && found->kind == Kind::Bool ? found->boolean : fallback;
}

std::string Value::textOr(std::string_view key, std::string fallback) const
{
    const Value* found = find(key);
    return found != nullptr && found->kind == Kind::String ? found->text : std::move(fallback);
}

std::string write(const Value& value)
{
    std::string out;
    writeInto(value, out);
    return out;
}

std::optional<Value> parse(std::string_view text)
{
    return Reader(text).document();
}

} // namespace plotcore::json
