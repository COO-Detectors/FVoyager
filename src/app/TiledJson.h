#pragma once
// JSON as a Tiled server sends it, with an object's members in the order they
// came in: they may be a FITS header's cards, which QJsonObject would sort.

#include <QByteArray>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv::app::tiled {

struct JsonMember;

struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool flag = false;
    std::string text;                                  ///< a string (UTF-8), or a number as written
    std::vector<Json> items;                           ///< an array's
    std::vector<JsonMember> members;                   ///< an object's

    /// Throws fv::Failure if it is not JSON, or nested more than 100 deep.
    static Json parse(const QByteArray& text);

    bool isObject() const { return type == Type::Object; }
    bool isArray() const { return type == Type::Array; }
    /// A member; one that is null if there is none, so calls can be chained.
    const Json& operator[](std::string_view key) const;
    /// A string's text, else empty.
    std::string string() const { return type == Type::String ? text : std::string(); }
    std::optional<long long> integer() const;
};

struct JsonMember {
    std::string name;
    Json value;
};

} // namespace fv::app::tiled
