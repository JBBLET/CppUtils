#pragma once

#include <concepts>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace json {
// DOM: the in-memory JSON tree, shared by the reader and (later) the text parser.
struct Json;
using Array = std::vector<Json>;
using Object = std::map<std::string, Json, std::less<>>;

struct Json {
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> value;
    bool operator==(const Json&) const = default;  // deep comparison, through the variant, vector and map
};
}  // namespace json

/* ---------------------------------------------------------------------------
 * Type classification: NO SINGLE SOURCE OF TRUTH (yet)
 *   - json::serializer::impl::writeValue            (jsonSerialize.hpp)
 *   - json::reader::impl::reflectionReadFromNode    (jsonReader.hpp)
 * Each is an ordered if-constexpr chain. The concepts overlap (a map is a range, std::array is both a range
 * and tuple-like, a C-array decays enough to look Nullable), so the ORDER of each chain is part of the
 * format. Any change to one chain must be mirrored in the other, or written data stops round-tripping.
 * Drift that already happened: pair/tuple missing from the reader; char written as a string but read as a
 * number; C-arrays caught by Nullable on the write side.
 *
 * Intentional asymmetries (writable, not readable):
 *   - std::string_view, char*, raw pointers: nothing owns the data on read
 *   - Nullable (write) vs ReadableNullable (read): reading must know which wrapper to construct
 *
 * Planned fix: classify once, here, e.g.
 *     enum class Kind { Bool, Char, Number, Enum, String, Nullable, Map, Range, Tuple, Variant, Object,
 *                       Unsupported };
 *     template <class T> consteval Kind kindOf();
 * and have both dispatchers branch on kindOf<T>() so they agree by construction (and the ordering rules can
 * be unit-tested with static_asserts).
 * ------------------------------------------------------------------------- */

namespace json::impl {
// Containers
template <class T>
concept RangeLike = std::ranges::range<T>;

template <class T>
concept MapLike = RangeLike<T> && requires {
    typename T::key_type;
    typename T::mapped_type;
} && (std::is_same_v<typename T::value_type, std::pair<const typename T::key_type, typename T::mapped_type>>);

// Key converts both ways with std::string: the map is written/read as a JSON object, otherwise as an entry array
template <class K>
concept StringKey = std::constructible_from<std::string, K> && std::constructible_from<K, std::string>;

// Nullable
template <class T>
concept Nullable = requires(const T& t) {
    static_cast<bool>(t);  // has a value (is non null)
    *t;                    // dereferenceable
} && !std::is_array_v<T>;

template <class>
struct is_optional : std::false_type {};

template <class U>
struct is_optional<std::optional<U>> : std::true_type {
    using value_type = U;
};

template <class>
struct is_unique_ptr : std::false_type {};

template <class U>
struct is_unique_ptr<std::unique_ptr<U>> : std::true_type {
    using value_type = U;
};

template <class>
struct is_shared_ptr : std::false_type {};

template <class U>
struct is_shared_ptr<std::shared_ptr<U>> : std::true_type {
    using value_type = U;
};

template <class T>
concept ReadableNullable = is_optional<T>::value || is_unique_ptr<T>::value || is_shared_ptr<T>::value;

// String Like
template <class T>
concept StringLikeWritable = std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view>;

template <class T>
concept StringLikeReadable = std::is_same_v<T, std::string>;

// CStringLike
template <class T>
concept CStringLike = std::is_same_v<T, const char*> || std::is_same_v<T, char*>;

// Variant
template <class T>
concept VariantLike = requires { std::variant_size<T>::value; };

// Tuple,Pair
template <class T>
concept TupleLike = requires { std::tuple_size<T>::value; };

template <class R, class T>
concept NotSameAs = !std::same_as<std::remove_cvref_t<R>, T>;
}  // namespace json::impl
