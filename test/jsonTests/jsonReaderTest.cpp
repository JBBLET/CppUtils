#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <format>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "cpputils/exception.hpp"
#include "json/jsonReader.hpp"
#include "json/jsonSerialize.hpp"

// Reader tests: the DOM is built by hand until the text parser (R9) exists.
// Types rejected at compile time (static_assert, so not testable here): std::string_view, char*, const char*,
// raw pointers, std::forward_list, std::string_view map keys, C-array struct members.

using json::Array;
using json::Json;
using json::Object;
using json::reader::fromJson;
using json::serializer::toJson;

// ---- DOM builders ----------------------------------------------------------
namespace {
Json null() { return Json{nullptr}; }
Json boolean(bool b) { return Json{b}; }
Json num(double d) { return Json{d}; }
Json str(std::string s) { return Json{std::move(s)}; }
Json arr(std::initializer_list<Json> items) { return Json{Array(items)}; }
Json obj(
    std::initializer_list<std::pair<
        const std::string,
        Json>> fields) {
    return Json{Object(fields)};
}

// First line of the thrown cpputils::Exception's what() (the following lines are the stacktrace).
template <class F>
std::string errorOf(F&& read) {
    try {
        read();
    } catch (const cpputils::Exception& e) {
        const std::string what = e.what();
        return what.substr(0, what.find('\n'));
    }
    return "<no exception>";
}
}  // namespace

// ---- shared fixtures -------------------------------------------------------
// In a namespace: avoids ODR clashes with the writer tests' fixtures, and gives ADL a home for the
// fromSerialization / toSerialization hooks.
namespace reader_test {
enum Color { Red, Green, Blue };                  // unscoped: 0,1,2
enum class Status { Pending, Cleared, Settled };  // scoped:   0,1,2

struct Point {
    int x;
    int y;
    bool operator==(const Point&) const = default;
};
struct Line {
    Point a;
    Point b;
};

class Account {
 public:
    int id() const { return id_; }
    const std::string& owner() const { return owner_; }

 private:
    int id_ = 0;
    std::string owner_;
};

// Custom hooks: Vec3 <-> "1x2x3". The reader hook is found by ADL through std::type_identity<Vec3>, the writer
// hook through its Vec3 argument.
struct Vec3 {
    int x, y, z;
    bool operator==(const Vec3&) const = default;
};
inline Vec3 fromSerialization(
    const Json& node,
    std::type_identity<Vec3>) {
    const auto& s = std::get<std::string>(node.value);
    Vec3 v{};
    std::sscanf(s.c_str(), "%dx%dx%d", &v.x, &v.y, &v.z);
    return v;
}
inline std::string toSerialization(const Vec3& vec) { return std::format("{}x{}x{}", vec.x, vec.y, vec.z); }

struct Box {
    std::string label;
    Vec3 size;
};

// Hooks on an enum: they must win over the built-in enumerator-name path (hooks are checked first).
enum class Level { Low, High };
inline Level fromSerialization(
    const Json& node,
    std::type_identity<Level>) {
    return std::get<std::string>(node.value) == "lo" ? Level::Low : Level::High;
}
inline std::string toSerialization(Level level) { return level == Level::Low ? "lo" : "hi"; }

// A raw Json member: kept as-is on read, written back as-is.
struct Envelope {
    std::string kind;
    Json payload;
};
}  // namespace reader_test

using namespace reader_test;

// ============================================================================
// 1. Bool
// ============================================================================
TEST(
    ReadBoolTest,
    Values) {
    EXPECT_TRUE(fromJson<bool>(boolean(true)));
    EXPECT_FALSE(fromJson<bool>(boolean(false)));
}
TEST(
    ReadBoolTest,
    WrongKind) {
    EXPECT_EQ(errorOf([] { return fromJson<bool>(num(1)); }), "fromJson<bool>: expected bool, got number");
}

// ============================================================================
// 2. Numbers (checked narrowing for integers)
// ============================================================================
TEST(
    ReadNumberTest,
    Integers) {
    EXPECT_EQ(fromJson<int>(num(42)), 42);
    EXPECT_EQ(fromJson<int>(num(-7)), -7);
    EXPECT_EQ(fromJson<std::uint8_t>(num(255)), 255);
    EXPECT_EQ(fromJson<std::int64_t>(num(9007199254740992.0)), 9007199254740992);  // 2^53
}
TEST(
    ReadNumberTest,
    Floating) {
    EXPECT_DOUBLE_EQ(fromJson<double>(num(3.5)), 3.5);
    EXPECT_FLOAT_EQ(fromJson<float>(num(0.25)), 0.25f);
}
TEST(
    ReadNumberTest,
    IntegerRejectsFraction) {
    EXPECT_EQ(errorOf([] { return fromJson<int>(num(1.5)); }), "fromJson<int>: 1.5 has a fractional part");
}
TEST(
    ReadNumberTest,
    IntegerRejectsOutOfRange) {
    EXPECT_EQ(errorOf([] { return fromJson<std::uint8_t>(num(256)); }), "fromJson<unsigned char>: 256 is out of range");
    EXPECT_EQ(errorOf([] { return fromJson<unsigned>(num(-1)); }), "fromJson<unsigned int>: -1 is out of range");
}
TEST(
    ReadNumberTest,
    WrongKind) {
    EXPECT_EQ(errorOf([] { return fromJson<int>(str("42")); }), "fromJson<int>: expected number, got string");
}

// ============================================================================
// 3. Char (written as a 1-character string)
// ============================================================================
TEST(
    ReadCharTest,
    Value) {
    EXPECT_EQ(fromJson<char>(str("q")), 'q');
}
TEST(
    ReadCharTest,
    RejectsWrongLength) {
    EXPECT_EQ(
        errorOf([] { return fromJson<char>(str("ab")); }),
        "fromJson<char>: expected a 1-character string, got \"ab\"");
    EXPECT_EQ(
        errorOf([] { return fromJson<char>(str("")); }),
        "fromJson<char>: expected a 1-character string, got \"\"");
}
TEST(
    ReadCharTest,
    WrongKind) {
    EXPECT_EQ(errorOf([] { return fromJson<char>(num(65)); }), "fromJson<char>: expected string, got number");
}

// ============================================================================
// 4. String
// ============================================================================
TEST(
    ReadStringTest,
    Values) {
    EXPECT_EQ(fromJson<std::string>(str("hi")), "hi");
    EXPECT_EQ(fromJson<std::string>(str("")), "");  // empty string != null
}
TEST(
    ReadStringTest,
    NullIsNotAString) {
    // display_string_of spells std::string as its ABI name (std::__cxx11::basic_string<char>): match the stable part
    EXPECT_THAT(
        errorOf([] { return fromJson<std::string>(null()); }),
        testing::HasSubstr(">: expected string, got null"));
}

// ============================================================================
// 5. Enums (name, or underlying integer fallback)
// ============================================================================
TEST(
    ReadEnumTest,
    ByName) {
    EXPECT_EQ(fromJson<Status>(str("Cleared")), Status::Cleared);
    EXPECT_EQ(fromJson<Color>(str("Blue")), Blue);
}
TEST(
    ReadEnumTest,
    ByUnderlyingValue) {
    EXPECT_EQ(fromJson<Status>(num(2)), Status::Settled);
    EXPECT_EQ(static_cast<int>(fromJson<Status>(num(7))), 7);  // matches the writer's fallback for unnamed values
}
TEST(
    ReadEnumTest,
    UnknownName) {
    EXPECT_EQ(
        errorOf([] { return fromJson<Status>(str("Lost")); }),
        "fromJson<reader_test::Status>: unknown enumerator \"Lost\"");
}
TEST(
    ReadEnumTest,
    WrongKind) {
    EXPECT_EQ(
        errorOf([] { return fromJson<Status>(boolean(true)); }),
        "fromJson<reader_test::Status>: expected string or number, got bool");
}

// ============================================================================
// 6. Nullable (optional, unique_ptr, shared_ptr)
// ============================================================================
TEST(
    ReadNullableTest,
    Optional) {
    EXPECT_EQ(fromJson<std::optional<int>>(num(5)), 5);
    EXPECT_EQ(fromJson<std::optional<int>>(null()), std::nullopt);
}
TEST(
    ReadNullableTest,
    UniquePtr) {
    auto value = fromJson<std::unique_ptr<int>>(num(5));
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, 5);
    EXPECT_EQ(fromJson<std::unique_ptr<int>>(null()), nullptr);
}
TEST(
    ReadNullableTest,
    SharedPtr) {
    auto value = fromJson<std::shared_ptr<std::string>>(str("s"));
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, "s");
    EXPECT_EQ(fromJson<std::shared_ptr<std::string>>(null()), nullptr);
}
TEST(
    ReadNullableTest,
    InnerErrorNamesInnerType) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::optional<int>>(str("x")); }),
        "fromJson<int>: expected number, got string");
}

// ============================================================================
// 7. Sequences (appendable containers)
// ============================================================================
TEST(
    ReadSequenceTest,
    Vector) {
    EXPECT_EQ(fromJson<std::vector<int>>(arr({num(1), num(2), num(3)})), (std::vector<int>{1, 2, 3}));
    EXPECT_TRUE(fromJson<std::vector<int>>(arr({})).empty());
}
TEST(
    ReadSequenceTest,
    List) {
    EXPECT_EQ(fromJson<std::list<std::string>>(arr({str("a"), str("b")})), (std::list<std::string>{"a", "b"}));
}
TEST(
    ReadSequenceTest,
    Set) {
    EXPECT_EQ(fromJson<std::set<int>>(arr({num(3), num(1), num(3)})), (std::set<int>{1, 3}));
}
TEST(
    ReadSequenceTest,
    WrongKind) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::vector<int>>(obj({})); }),
        "fromJson<std::vector<int>>: expected array, got object");
}

// ============================================================================
// 8. Fixed-size: std::array
// ============================================================================
TEST(
    ReadStdArrayTest,
    Value) {
    EXPECT_EQ((fromJson<std::array<int, 2>>(arr({num(1), num(2)}))), (std::array<int, 2>{1, 2}));
}
TEST(
    ReadStdArrayTest,
    WrongSize) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::array<int, 2>>(arr({num(1)})); }),
        "fromJson<std::array<int, 2>>: expected 2 elements, got 1");
}

// ============================================================================
// 9. Maps: string-like key -> JSON object
// ============================================================================
TEST(
    ReadMapTest,
    StringKeyFromObject) {
    auto m = fromJson<std::map<std::string, int>>(obj({{"a", num(1)}, {"b", num(2)}}));
    EXPECT_EQ(m, (std::map<std::string, int>{{"a", 1}, {"b", 2}}));
}
TEST(
    ReadMapTest,
    StringKeyWrongKind) {
    EXPECT_THAT(
        errorOf([] { return fromJson<std::map<std::string, int>>(arr({})); }),
        testing::AllOf(testing::StartsWith("fromJson<std::map<"), testing::HasSubstr(">: expected object, got array")));
}

// ============================================================================
// 10. Maps: any other key -> entry array [{"key":k,"value":v}]
// ============================================================================
TEST(
    ReadMapTest,
    NonStringKeyFromEntryArray) {
    auto m = fromJson<std::map<int, int>>(
        arr({obj({{"key", num(1)}, {"value", num(10)}}), obj({{"key", num(2)}, {"value", num(20)}})}));
    EXPECT_EQ(m, (std::map<int, int>{{1, 10}, {2, 20}}));
}
TEST(
    ReadMapTest,
    EntryMustBeObject) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::map<int, int>>(arr({num(1)})); }),
        "fromJson<std::map<int, int>>: expected object, got number");
}
TEST(
    ReadMapTest,
    EntryMissingField) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::map<int, int>>(arr({obj({{"key", num(1)}})})); }),
        "fromJson<std::map<int, int>>: missing field \"value\"");
}

// ============================================================================
// 11. Tuple, pair (positional array)
// ============================================================================
TEST(
    ReadTupleTest,
    Pair) {
    EXPECT_EQ((fromJson<std::pair<int, std::string>>(arr({num(1), str("b")}))), (std::pair<int, std::string>{1, "b"}));
}
TEST(
    ReadTupleTest,
    Tuple) {
    EXPECT_EQ(
        (fromJson<std::tuple<int, double, bool>>(arr({num(1), num(2.5), boolean(true)}))),
        (std::tuple<int, double, bool>{1, 2.5, true}));
}
TEST(
    ReadTupleTest,
    WrongLength) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::pair<int, int>>(arr({num(1)})); }),
        "fromJson<std::pair<int, int>>: expected 2 elements, got 1");
}

// ============================================================================
// 12. Variant (index-tagged {"index":i,"value":v})
// ============================================================================
using IntOrString = std::variant<int, std::string>;

TEST(
    ReadVariantTest,
    EachAlternative) {
    EXPECT_EQ(fromJson<IntOrString>(obj({{"index", num(0)}, {"value", num(4)}})), IntOrString{4});
    EXPECT_EQ(fromJson<IntOrString>(obj({{"index", num(1)}, {"value", str("x")}})), IntOrString{"x"});
}
TEST(
    ReadVariantTest,
    IndexOutOfRange) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::variant<int, bool>>(obj({{"index", num(5)}, {"value", num(1)}})); }),
        "fromJson<std::variant<int, bool>>: index 5 is out of range (2 alternatives)");
}
TEST(
    ReadVariantTest,
    ValuelessIsRejected) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::variant<int, bool>>(obj({{"index", null()}, {"value", null()}})); }),
        "fromJson<std::variant<int, bool>>: index is null, a valueless variant cannot be reconstructed");
}
TEST(
    ReadVariantTest,
    MissingField) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::variant<int, bool>>(obj({{"value", num(1)}})); }),
        "fromJson<std::variant<int, bool>>: missing field \"index\"");
}
TEST(
    ReadVariantTest,
    ValueMustMatchAlternative) {
    EXPECT_EQ(
        errorOf([] { return fromJson<std::variant<int, bool>>(obj({{"index", num(1)}, {"value", num(1)}})); }),
        "fromJson<bool>: expected bool, got number");
}

// ============================================================================
// 13. Objects (reflection over data members, private included)
// ============================================================================
TEST(
    ReadObjectTest,
    Flat) {
    EXPECT_EQ(fromJson<Point>(obj({{"x", num(1)}, {"y", num(2)}})), (Point{1, 2}));
}
TEST(
    ReadObjectTest,
    PrivateMembers) {
    auto a = fromJson<Account>(obj({{"id_", num(7)}, {"owner_", str("jb")}}));
    EXPECT_EQ(a.id(), 7);
    EXPECT_EQ(a.owner(), "jb");
}
TEST(
    ReadObjectTest,
    UnknownFieldsAreIgnored) {
    EXPECT_EQ(fromJson<Point>(obj({{"x", num(1)}, {"y", num(2)}, {"z", num(3)}})), (Point{1, 2}));
}
TEST(
    ReadObjectTest,
    MissingField) {
    EXPECT_EQ(
        errorOf([] { return fromJson<Point>(obj({{"x", num(1)}})); }),
        "fromJson<reader_test::Point>: missing field \"y\"");
}
TEST(
    ReadObjectTest,
    WrongKind) {
    EXPECT_EQ(
        errorOf([] { return fromJson<Point>(arr({num(1), num(2)})); }),
        "fromJson<reader_test::Point>: expected object, got array");
}

// ============================================================================
// 14. Custom reader hook (ADL fromSerialization), also as a nested member
// ============================================================================
TEST(
    ReadCustomTest,
    TopLevel) {
    EXPECT_EQ(fromJson<Vec3>(str("10x5x3")), (Vec3{10, 5, 3}));
}
TEST(
    ReadCustomTest,
    AsMember) {
    auto box = fromJson<Box>(obj({{"label", str("crate")}, {"size", str("1x2x3")}}));
    EXPECT_EQ(box.label, "crate");
    EXPECT_EQ(box.size, (Vec3{1, 2, 3}));
}

// ============================================================================
// 15. Nested: array format at the top (arrays of arrays / tuples / objects)
// ============================================================================
TEST(
    ReadNestedTest,
    ArrayFormat) {
    using Route = std::pair<std::string, std::vector<Point>>;
    // [["north", [{"x":0,"y":0},{"x":0,"y":5}]], ["empty", []]]
    const Json root = arr({
        arr({str("north"), arr({obj({{"x", num(0)}, {"y", num(0)}}), obj({{"x", num(0)}, {"y", num(5)}})})}),
        arr({str("empty"), arr({})}),
    });

    auto routes = fromJson<std::vector<Route>>(root);
    ASSERT_EQ(routes.size(), 2u);
    EXPECT_EQ(routes[0].first, "north");
    EXPECT_EQ(routes[0].second, (std::vector<Point>{{0, 0}, {0, 5}}));
    EXPECT_EQ(routes[1].first, "empty");
    EXPECT_TRUE(routes[1].second.empty());

    auto grid = fromJson<std::vector<std::array<int, 2>>>(arr({arr({num(1), num(2)}), arr({num(3), num(4)})}));
    EXPECT_EQ(grid, (std::vector<std::array<int, 2>>{{1, 2}, {3, 4}}));
}
TEST(
    ReadNestedTest,
    ArrayFormatErrorNamesInnermostType) {
    using Route = std::pair<std::string, std::vector<Point>>;
    const Json root = arr({arr({str("north"), arr({obj({{"x", num(0)}})})})});
    EXPECT_EQ(
        errorOf([&] { return fromJson<std::vector<Route>>(root); }),
        "fromJson<reader_test::Point>: missing field \"y\"");
}

// ============================================================================
// 16. Nested: object format at the top (struct of structs / maps / wrappers)
// ============================================================================
struct Portfolio {
    std::string name;
    Status status;
    Line route;
    std::map<std::string, std::vector<int>> buckets;
    std::map<int, Point> byId;
    std::optional<Point> origin;
    std::unique_ptr<Point> owned;
    std::variant<int, Point> anchor;
};

TEST(
    ReadNestedTest,
    ObjectFormat) {
    const Json root = obj({
        {"name", str("book")},
        {"status", str("Settled")},
        {"route", obj({{"a", obj({{"x", num(1)}, {"y", num(2)}})}, {"b", obj({{"x", num(3)}, {"y", num(4)}})}})},
        {"buckets", obj({{"even", arr({num(2), num(4)})}, {"odd", arr({})}})},
        {"byId", arr({obj({{"key", num(9)}, {"value", obj({{"x", num(9)}, {"y", num(9)}})}})})},
        {"origin", null()},
        {"owned", obj({{"x", num(5)}, {"y", num(6)}})},
        {"anchor", obj({{"index", num(1)}, {"value", obj({{"x", num(7)}, {"y", num(8)}})}})},
    });

    auto p = fromJson<Portfolio>(root);
    EXPECT_EQ(p.name, "book");
    EXPECT_EQ(p.status, Status::Settled);
    EXPECT_EQ(p.route.a, (Point{1, 2}));
    EXPECT_EQ(p.route.b, (Point{3, 4}));
    EXPECT_EQ(p.buckets, (std::map<std::string, std::vector<int>>{{"even", {2, 4}}, {"odd", {}}}));
    EXPECT_EQ(p.byId, (std::map<int, Point>{{9, {9, 9}}}));
    EXPECT_EQ(p.origin, std::nullopt);
    ASSERT_NE(p.owned, nullptr);
    EXPECT_EQ(*p.owned, (Point{5, 6}));
    EXPECT_EQ(p.anchor, (std::variant<int, Point>{Point{7, 8}}));
}
TEST(
    ReadNestedTest,
    ObjectFormatErrorNamesInnermostType) {
    // {"route": {"a": {"x":1,"y":2}, "b": {"x":3}}}: the failure is two objects deep
    const Json root = obj({{"route", obj({{"a", obj({{"x", num(1)}, {"y", num(2)}})}, {"b", obj({{"x", num(3)}})}})}});
    struct Holder {
        Line route;
    };
    EXPECT_EQ(errorOf([&] { return fromJson<Holder>(root); }), "fromJson<reader_test::Point>: missing field \"y\"");
}

// ============================================================================
// 17. Custom writer hook (ADL toSerialization) and round trip with the reader hook
// ============================================================================
TEST(
    WriteCustomTest,
    TopLevel) {
    EXPECT_EQ(toJson(Vec3{1, 2, 3}), "\"1x2x3\"");  // the hook returns a std::string, written as a JSON string
}
TEST(
    WriteCustomTest,
    AsMember) {
    EXPECT_EQ(toJson(Box{"crate", {1, 2, 3}}), R"({"label":"crate","size":"1x2x3"})");
}
TEST(
    WriteCustomTest,
    HookWinsOverEnumPath) {
    EXPECT_EQ(toJson(Level::High), "\"hi\"");  // not "High"
    EXPECT_EQ(fromJson<Level>(str("lo")), Level::Low);
}
TEST(
    WriteCustomTest,
    RoundTrip) {
    // No text parser yet (R9): check the writer's text against the DOM the reader accepts.
    const Box box{"crate", {4, 5, 6}};
    const Json dom = obj({{"label", str("crate")}, {"size", str("4x5x6")}});
    EXPECT_EQ(toJson(box), toJson(dom));
    const Box back = fromJson<Box>(dom);
    EXPECT_EQ(back.label, box.label);
    EXPECT_EQ(back.size, box.size);
}

// ============================================================================
// 18. Json passthrough: a Json value is written as its JSON text and read as a copy
// ============================================================================
TEST(
    JsonPassthroughTest,
    WriteScalars) {
    EXPECT_EQ(toJson(null()), "null");
    EXPECT_EQ(toJson(boolean(true)), "true");
    EXPECT_EQ(toJson(num(2.5)), "2.5");
    EXPECT_EQ(toJson(str("a\"b")), R"("a\"b")");
}
TEST(
    JsonPassthroughTest,
    WriteContainers) {
    EXPECT_EQ(toJson(arr({})), "[]");
    EXPECT_EQ(toJson(obj({})), "{}");
    EXPECT_EQ(toJson(obj({{"a", arr({num(1), null()})}})), R"({"a":[1,null]})");
    EXPECT_EQ(toJson(obj({{"b", num(2)}, {"a", num(1)}})), R"({"a":1,"b":2})");  // std::map orders keys
}
TEST(
    JsonPassthroughTest,
    ReadIsIdentity) {
    const Json dom = obj({{"a", arr({num(1), null(), boolean(false)})}, {"b", obj({{"c", str("x")}})}});
    EXPECT_EQ(fromJson<Json>(dom), dom);
}
TEST(
    JsonPassthroughTest,
    AsMember) {
    const Json dom = obj({{"kind", str("event")}, {"payload", obj({{"id", num(7)}, {"tags", arr({str("t")})}})}});
    const Envelope e = fromJson<Envelope>(dom);
    EXPECT_EQ(e.kind, "event");
    EXPECT_EQ(e.payload, (obj({{"id", num(7)}, {"tags", arr({str("t")})}})));
    EXPECT_EQ(toJson(e), R"({"kind":"event","payload":{"id":7,"tags":["t"]}})");
}
