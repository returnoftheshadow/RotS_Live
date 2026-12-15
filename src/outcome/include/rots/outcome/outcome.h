#pragma once

#include <utility>
#include <variant>

namespace rots::outcome {

// The response required at a failed boundary.
enum class ErrorCategory {
    Rejected, // A caller can correct the request.
    Io, // An external operation failed.
    Contract // A programming invariant was violated.
};

// Exactly one value or failure. Inspect the active arm without throwing.
template <class Value, class Error>
class [[nodiscard]] Outcome {
public:
    // Transfer a successful result into the outcome.
    static Outcome success(Value value) { return Outcome(std::in_place_index<0>, std::move(value)); }
    // Transfer the reason for failure into the outcome.
    static Outcome failure(Error error) { return Outcome(std::in_place_index<1>, std::move(error)); }
    // True only for success.
    explicit operator bool() const noexcept { return result.index() == 0; }
    // Borrow the value, or null on failure.
    const Value* value() const & noexcept { return std::get_if<0>(&result); }
    // Borrow the reason, or null on success.
    const Error* error() const & noexcept { return std::get_if<1>(&result); }
    const Value* value() const && = delete;
    const Error* error() const && = delete;

private:
    template <std::size_t Index, class Payload>
    Outcome(std::in_place_index_t<Index> index, Payload&& payload)
        : result(index, std::forward<Payload>(payload))
    {
    }

    // Indexing distinguishes success and failure even when both types are identical.
    std::variant<Value, Error> result;
};

// A fallible operation with no payload on success.
using Status = Outcome<std::monostate, ErrorCategory>;

} // namespace rots::outcome
