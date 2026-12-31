#include "TiledJson.h"

#include "fv/core/Error.h"

#include <charconv>
#include <cstdint>
#include <utility>

namespace fv::app::tiled {

namespace {

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    Json document() {
        Json out = value(0);
        space();
        if (i_ != s_.size()) fail();
        return out;
    }

private:
    static constexpr int kDeepest = 100;

    [[noreturn]] void fail() const {
        throw Failure("the server's reply is not valid JSON (at byte " + std::to_string(i_) + ")");
    }
    void space() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\r' || s_[i_] == '\t')) ++i_;
    }
    bool eat(char c) {
        space();
        if (i_ >= s_.size() || s_[i_] != c) return false;
        ++i_;
        return true;
    }
    void need(char c) {
        if (!eat(c)) fail();
    }
    bool word(std::string_view w) {
        if (!s_.substr(i_).starts_with(w)) return false;
        i_ += w.size();
        return true;
    }

    Json value(int depth) {
        if (depth > kDeepest) throw Failure("the server's reply is nested too deeply");
        space();
        if (i_ >= s_.size()) fail();
        Json out;
        if (s_[i_] == '{') {
            ++i_;
            out.type = Json::Type::Object;
            if (eat('}')) return out;
            do {
                space();
                std::string key = string();
                need(':');
                out.members.push_back({std::move(key), value(depth + 1)});
            } while (eat(','));
            need('}');
        } else if (s_[i_] == '[') {
            ++i_;
            out.type = Json::Type::Array;
            if (eat(']')) return out;
            do out.items.push_back(value(depth + 1));
            while (eat(','));
            need(']');
        } else if (s_[i_] == '"') {
            out.type = Json::Type::String;
            out.text = string();
        } else if (word("true")) {
            out.type = Json::Type::Bool;
            out.flag = true;
        } else if (word("false")) {
            out.type = Json::Type::Bool;
        } else if (!word("null")) {
            out.type = Json::Type::Number;
            const std::size_t end = std::min(s_.find_first_not_of("+-.0123456789eE", i_), s_.size());
            if (end == i_) fail();
            out.text = s_.substr(i_, end - i_);
            i_ = end;
        }
        return out;
    }

    std::uint32_t hex4() {
        std::uint32_t code = 0;
        if (s_.size() - i_ < 4) fail();
        const auto [end, error] = std::from_chars(s_.data() + i_, s_.data() + i_ + 4, code, 16);
        if (error != std::errc() || end != s_.data() + i_ + 4) fail();
        i_ += 4;
        return code;
    }

    static void append(std::string& out, std::uint32_t c) {
        const auto byte = [&out](std::uint32_t b) { out += static_cast<char>(static_cast<unsigned char>(b)); };
        if (c < 0x80) {
            byte(c);
        } else if (c < 0x800) {
            byte(0xC0 | (c >> 6));
            byte(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            byte(0xE0 | (c >> 12));
            byte(0x80 | ((c >> 6) & 0x3F));
            byte(0x80 | (c & 0x3F));
        } else {
            byte(0xF0 | (c >> 18));
            byte(0x80 | ((c >> 12) & 0x3F));
            byte(0x80 | ((c >> 6) & 0x3F));
            byte(0x80 | (c & 0x3F));
        }
    }

    std::string string() {
        if (i_ >= s_.size() || s_[i_] != '"') fail();
        ++i_;
        std::string out;
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"') return out;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i_ >= s_.size()) fail();
            switch (const char e = s_[i_++]) {
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                std::uint32_t code = hex4();
                if (code >= 0xD800 && code < 0xDC00 && word("\\u")) {   // the two halves of one character
                    const std::uint32_t low = hex4();
                    code = low >= 0xDC00 && low < 0xE000 ? 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00) : 0xFFFD;
                } else if (code >= 0xD800 && code < 0xE000) {
                    code = 0xFFFD;
                }
                append(out, code);
                break;
            }
            case '"':
            case '\\':
            case '/': out += e; break;
            default: fail();
            }
        }
        fail();
    }

    std::string_view s_;
    std::size_t i_ = 0;
};

} // namespace

Json Json::parse(const QByteArray& text) {
    return Parser(std::string_view(text.constData(), static_cast<std::size_t>(text.size()))).document();
}

const Json& Json::operator[](std::string_view key) const {
    static const Json none;
    for (const auto& [name, value] : members)
        if (name == key) return value;
    return none;
}

std::optional<long long> Json::integer() const {
    long long out = 0;
    if (type != Type::Number) return std::nullopt;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
    return error == std::errc() && end == text.data() + text.size() ? std::optional(out) : std::nullopt;
}

} // namespace fv::app::tiled
