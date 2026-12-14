#pragma once

/*This is a reflection/Concept based Json Serializer it requires C++26 -freflection capabilities on GCC16*/
#include <meta>

#include <cmath>
#include <concepts>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

#include "cpputils/error.hpp"
#include "json/json.hpp"

namespace json::reader {
using json::Array;
using json::Json;
using json::Object;

namespace impl {

using namespace json::impl;

// Utility

// Human-readable name of T for error messages, e.g. "std::vector<int>".
template <class T>
inline constexpr std::string_view typeName = std::meta::display_string_of(^^T);

// Name of the JSON kind a DOM alternative represents.
template <class Alt>
consteval std::string_view kindNameOf() {
    if constexpr (std::is_same_v<Alt, std::nullptr_t>) {
        return "null";
    } else if constexpr (std::is_same_v<Alt, bool>) {
        return "bool";
    } else if constexpr (std::is_same_v<Alt, double>) {
        return "number";
    } else if constexpr (std::is_same_v<Alt, std::string>) {
        return "string";
    } else if constexpr (std::is_same_v<Alt, Array>) {
        return "array";
    } else if constexpr (std::is_same_v<Alt, Object>) {
        return "object";
    } else {
        static_assert(false, "kindNameOf: not a Json alternative");
    }
}

// Name of the JSON kind a node actually holds.
inline std::string_view kindName(const Json& node) {
    return std::visit([]<class Alt>(const Alt&) { return kindNameOf<Alt>(); }, node.value);
}

// Returns the node as alternative Alt, or throws naming the target type T, the expected and the actual kind.
template <
    class Alt,
    class T>
const Alt& expectKind(const Json& node) {
    const Alt* p = std::get_if<Alt>(&node.value);
    cpputils::ensure(p, "fromJson<{}>: expected {}, got {}", typeName<T>, kindNameOf<Alt>(), kindName(node));
    return *p;
}

// Returns object[key], or throws naming the target type T and the missing field.
template <class T>
const Json& requireField(
    const Object& object,
    std::string_view key) {
    auto it = object.find(key);
    cpputils::ensure(it != object.end(), "fromJson<{}>: missing field \"{}\"", typeName<T>, key);
    return it->second;
}

// forward declaration
template <class T>
T readValue(const Json& node);

// String
template <class T>
T readString(const Json& node) {
    return expectKind<std::string, T>(node);
}

// Arithmetic (Bool, Char, Numbers)
template <std::integral T>
T checkedToInt(double d) {
    cpputils::ensure(std::isfinite(d), "fromJson<{}>: {} is not a finite number", typeName<T>, d);
    cpputils::ensure(d == std::trunc(d), "fromJson<{}>: {} has a fractional part", typeName<T>, d);

    if constexpr (std::is_signed_v<T>) {
        constexpr double lo = -std::ldexp(1.0, std::numeric_limits<T>::digits);
        constexpr double hi = std::ldexp(1.0, std::numeric_limits<T>::digits);
        cpputils::ensure(d >= lo && d < hi, "fromJson<{}>: {} is out of range", typeName<T>, d);
    } else {
        constexpr double hi = std::ldexp(1.0, std::numeric_limits<T>::digits);
        cpputils::ensure(d >= 0.0 && d < hi, "fromJson<{}>: {} is out of range", typeName<T>, d);
    }
    return static_cast<T>(d);
}

template <class T>
T readArithmetic(const Json& node) {
    if constexpr (std::is_same_v<T, bool>) {
        return expectKind<bool, T>(node);
    } else if constexpr (std::is_same_v<T, char>) {
        const std::string& s = expectKind<std::string, T>(node);
        cpputils::ensure(s.size() == 1, "fromJson<char>: expected a 1-character string, got \"{}\"", s);
        return s[0];
    } else {
        const double d = expectKind<double, T>(node);
        if constexpr (std::integral<T>) {
            return checkedToInt<T>(d);
        } else {
            return static_cast<T>(d);
        }
    }
}

// Enums
template <class T>
T readEnum(const Json& node) {
    if (const auto* name = std::get_if<std::string>(&node.value)) {
        constexpr static auto enums = std::define_static_array(std::meta::enumerators_of(^^T));
        template for (constexpr auto e : enums) {
            if (*name == std::meta::identifier_of(e)) return [:e:];
        }
        cpputils::fail("fromJson<{}>: unknown enumerator \"{}\"", typeName<T>, *name);
    } else if (std::holds_alternative<double>(node.value)) {
        return static_cast<T>(readArithmetic<std::underlying_type_t<T>>(node));
    }
    cpputils::fail("fromJson<{}>: expected string or number, got {}", typeName<T>, kindName(node));
}

// Nullable
template <class T>
T readNullable(const Json& node) {
    if (std::holds_alternative<std::nullptr_t>(node.value)) {
        return T{};
    }
    if constexpr (is_optional<T>::value) {
        using U = is_optional<T>::value_type;
        return T{readValue<U>(node)};
    } else if constexpr (is_shared_ptr<T>::value) {
        using U = is_shared_ptr<T>::value_type;
        return std::make_shared<U>(readValue<U>(node));
    } else if constexpr (is_unique_ptr<T>::value) {
        using U = is_unique_ptr<T>::value_type;
        return std::make_unique<U>(readValue<U>(node));
    } else {
        static_assert(false, "readNullable: T is not a ReadableNullable (optional, unique_ptr, shared_ptr)");
    }
}

// Map
// {"k1": v1, "k2": v2}: keys that convert both ways with std::string (StringKey)
template <class T>
T readMapFromObject(const Object& object) {
    T out{};
    using K = T::key_type;
    using V = T::mapped_type;
    for (const auto& [key, value] : object) {
        out.emplace(K(key), readValue<V>(value));
    }
    return out;
}

// [{"key": k1, "value": v1}, ...]: any other key type
template <class T>
T readMapFromEntryArray(const Array& entries) {
    T out{};
    using K = T::key_type;
    using V = T::mapped_type;
    for (const auto& entry : entries) {
        const Object& fields = expectKind<Object, T>(entry);
        out.emplace(readValue<K>(requireField<T>(fields, "key")), readValue<V>(requireField<T>(fields, "value")));
    }
    return out;
}

template <class T>
T readMap(const Json& node) {
    static_assert(
        !std::is_same_v<typename T::key_type, std::string_view>,
        "fromJson: std::string_view map keys would dangle into the Json DOM, use std::string keys");
    if constexpr (StringKey<typename T::key_type>) {
        return readMapFromObject<T>(expectKind<Object, T>(node));
    } else {
        return readMapFromEntryArray<T>(expectKind<Array, T>(node));
    }
}

// Range
template <class T, class E>
concept Appendable = requires(T& c, E e) { c.insert(c.end(), e); };  // vector/set/list/deque — NOT std::array

template <class T>
concept Reservable = requires(T& c, std::size_t n) { c.reserve(n); };  // non-const; vector only (+unordered)

template <class T>
T readRange(const Json& node) {
    const Array& elements = expectKind<Array, T>(node);
    using M = std::ranges::range_value_t<T>;
    T out{};

    if constexpr (Appendable<T, M>) {
        if constexpr (Reservable<T>) out.reserve(elements.size());
        for (const auto& el : elements) {
            out.insert(out.end(), readValue<M>(el));
        }
    } else if constexpr (TupleLike<T>) {  // fixed-size: std::array
        cpputils::ensure(
            elements.size() == out.size(),
            "fromJson<{}>: expected {} elements, got {}",
            typeName<T>,
            out.size(),
            elements.size());
        for (std::size_t i = 0; i < out.size(); i++) out[i] = readValue<M>(elements[i]);
    } else {
        static_assert(
            false,
            "fromJson: range is neither appendable (insert at end) nor fixed-size (std::array), "
            "e.g. std::forward_list is not supported");
    }
    return out;
}

// Tuple, Pair
template <class T>
T readTuple(const Json& node) {
    const Array& elements = expectKind<Array, T>(node);
    cpputils::ensure(
        elements.size() == std::tuple_size_v<T>,
        "fromJson<{}>: expected {} elements, got {}",
        typeName<T>,
        std::tuple_size_v<T>,
        elements.size());

    return [&]<std::size_t... I>(std::index_sequence<I...>) {
        return T{readValue<std::tuple_element_t<I, T>>(elements[I])...};
    }(std::make_index_sequence<std::tuple_size_v<T>>{});
}

// Variant: {"index": i, "value": v}
template <class T>
T readVariant(const Json& node) {
    const Object& fields = expectKind<Object, T>(node);
    const Json& indexNode = requireField<T>(fields, "index");
    cpputils::ensure(
        !std::holds_alternative<std::nullptr_t>(indexNode.value),
        "fromJson<{}>: index is null, a valueless variant cannot be reconstructed",
        typeName<T>);
    const Json& valueNode = requireField<T>(fields, "value");
    const auto index = readValue<std::size_t>(indexNode);
    cpputils::ensure(
        index < std::variant_size_v<T>,
        "fromJson<{}>: index {} is out of range ({} alternatives)",
        typeName<T>,
        index,
        std::variant_size_v<T>);

    return [&]<std::size_t... I>(std::index_sequence<I...>) {
        std::optional<T> out;
        ((index == I
              ? (out.emplace(std::in_place_index<I>, readValue<std::variant_alternative_t<I, T>>(valueNode)), true)
              : false) ||
         ...);
        return std::move(*out);  // index was range-checked above, so exactly one alternative matched
    }(std::make_index_sequence<std::variant_size_v<T>>{});
}

// Object
template <class T>
T readObject(const Json& node) {
    T out{};
    constexpr static auto members =
        std::define_static_array(std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()));
    const Object& fields = expectKind<Object, T>(node);
    template for (constexpr auto m : members) {
        if constexpr (std::meta::has_identifier(m)) {
            using M = typename[:std::meta::type_of(m):];
            static_assert(
                !std::is_array_v<M>,
                "fromJson: C-array members are not readable yet (R8), use std::array or std::vector");
            out.[:m:] = readValue<M>(requireField<T>(fields, std::meta::identifier_of(m)));
        }
    }
    return out;
}

inline Json readJson(const Json& node) { return node; }

template <class T>
concept HasCustomReader = requires(const Json& json) {
    { fromSerialization(json, std::type_identity<T>{}) } -> std::same_as<T>;
};

// Dispatcher: mirrors json::serializer::impl::writeValue, see "Type classification" in json.hpp.
template <class T>
T reflectionReadFromNode(const Json& node) {
    /* Ordering is significant: the checks are not mutually exclusive.
     *  - Rejections come first, so an unsupported type is never silently routed to a generic reader
     *    (std::string_view is a range, const char* is a pointer).
     *  - MapLike before RangeLike: a map is a range.
     *  - RangeLike before TupleLike: std::array is both, and the writer treats it as a range. */
    if constexpr (std::is_same_v<T, std::string_view>) {
        static_assert(false, "fromJson: std::string_view would dangle into the Json DOM, read a std::string");
    } else if constexpr (std::is_same_v<T, Json>) {
        return readJson(node);
    } else if constexpr (CStringLike<T>) {
        static_assert(false, "fromJson: char* has no owner for its buffer, read a std::string");
    } else if constexpr (std::is_pointer_v<T>) {
        static_assert(
            false,
            "fromJson: raw pointers are not readable (ownership), use std::optional, std::unique_ptr "
            "or std::shared_ptr");
    } else if constexpr (std::is_arithmetic_v<T>) {
        return readArithmetic<T>(node);
    } else if constexpr (std::is_enum_v<T>) {
        return readEnum<T>(node);
    } else if constexpr (StringLikeReadable<T>) {
        return readString<T>(node);
    } else if constexpr (ReadableNullable<T>) {
        return readNullable<T>(node);
    } else if constexpr (MapLike<T>) {
        return readMap<T>(node);
    } else if constexpr (RangeLike<T>) {
        return readRange<T>(node);
    } else if constexpr (VariantLike<T>) {
        return readVariant<T>(node);
    } else if constexpr (TupleLike<T>) {
        return readTuple<T>(node);
    } else if constexpr (std::is_class_v<T>) {
        return readObject<T>(node);
    } else {
        static_assert(false, "fromJson: unsupported type");
    }
}

template <class T>
T readValue(const Json& node) {
    if constexpr (HasCustomReader<T>) {
        return fromSerialization(node, std::type_identity<T>{});
    } else {
        return reflectionReadFromNode<T>(node);
    }
}
}  // namespace impl

template <class T>
T fromJson(const Json& root) {
    return impl::readValue<T>(root);
}
}  // namespace json::reader
