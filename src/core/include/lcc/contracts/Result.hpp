#pragma once

#include "lcc/contracts/Error.hpp"

#include <cassert>
#include <type_traits>
#include <utility>
#include <variant>

namespace lcc {

/// C++20 discriminated result type (std::expected is intentionally not used).
///
/// Preconditions and misuse semantics (consistent between Result<T, E> and Result<void, E>):
/// - Calling value() requires hasValue() == true.
/// - Calling error() requires hasValue() == false.
/// - Violating a precondition triggers assert(...) in Debug builds and throws
///   std::bad_variant_access in Release builds (never undefined behaviour).
/// - Rvalue-qualified value() && and error() && return by value to prevent
///   dangling references into temporary Result objects.
/// - T and E must be distinct types.
template <typename T, typename E = Error>
class [[nodiscard]] Result {
    static_assert(!std::is_same_v<T, E>, "Result<T, E> requires T and E to be distinct types");

public:
    static Result ok(T value) { return Result(std::move(value)); }
    static Result err(E error) { return Result(std::move(error)); }

    [[nodiscard]] bool hasValue() const noexcept { return std::holds_alternative<T>(storage_); }
    [[nodiscard]] explicit operator bool() const noexcept { return hasValue(); }

    /// Precondition: hasValue() == true. Throws std::bad_variant_access if violated.
    [[nodiscard]] const T& value() const& {
        assert(hasValue() && "Result::value() called on error Result");
        return std::get<T>(storage_);
    }

    /// Precondition: hasValue() == true. Throws std::bad_variant_access if violated.
    [[nodiscard]] T& value() & {
        assert(hasValue() && "Result::value() called on error Result");
        return std::get<T>(storage_);
    }

    /// Precondition: hasValue() == true. Returns by value to avoid dangling references.
    [[nodiscard]] T value() && {
        assert(hasValue() && "Result::value() called on error Result");
        return std::get<T>(std::move(storage_));
    }

    /// Precondition: hasValue() == false. Throws std::bad_variant_access if violated.
    [[nodiscard]] const E& error() const& {
        assert(!hasValue() && "Result::error() called on ok Result");
        return std::get<E>(storage_);
    }

    /// Precondition: hasValue() == false. Throws std::bad_variant_access if violated.
    [[nodiscard]] E& error() & {
        assert(!hasValue() && "Result::error() called on ok Result");
        return std::get<E>(storage_);
    }

    /// Precondition: hasValue() == false. Returns by value to avoid dangling references.
    [[nodiscard]] E error() && {
        assert(!hasValue() && "Result::error() called on ok Result");
        return std::get<E>(std::move(storage_));
    }

    [[nodiscard]] T valueOr(T fallback) const {
        return hasValue() ? std::get<T>(storage_) : std::move(fallback);
    }

private:
    explicit Result(T value) : storage_(std::move(value)) {}
    explicit Result(E error) : storage_(std::move(error)) {}
    std::variant<T, E> storage_;
};

/// Specialization for operations that return no value on success.
/// Uses std::variant<std::monostate, E> so misuse behaviour matches Result<T, E>:
/// assert(...) in Debug builds and std::bad_variant_access in Release builds.
template <typename E>
class [[nodiscard]] Result<void, E> {
public:
    static Result ok() { return Result(); }
    static Result err(E error) { return Result(std::move(error)); }

    [[nodiscard]] bool hasValue() const noexcept { return std::holds_alternative<std::monostate>(storage_); }
    [[nodiscard]] explicit operator bool() const noexcept { return hasValue(); }

    /// Precondition: hasValue() == false. Throws std::bad_variant_access if violated.
    [[nodiscard]] const E& error() const& {
        assert(!hasValue() && "Result<void>::error() called on ok Result");
        return std::get<E>(storage_);
    }

    /// Precondition: hasValue() == false. Throws std::bad_variant_access if violated.
    [[nodiscard]] E& error() & {
        assert(!hasValue() && "Result<void>::error() called on ok Result");
        return std::get<E>(storage_);
    }

    /// Precondition: hasValue() == false. Returns by value to avoid dangling references.
    [[nodiscard]] E error() && {
        assert(!hasValue() && "Result<void>::error() called on ok Result");
        return std::get<E>(std::move(storage_));
    }

private:
    Result() : storage_(std::monostate{}) {}
    explicit Result(E error) : storage_(std::move(error)) {}
    std::variant<std::monostate, E> storage_;
};

} // namespace lcc
