#ifndef ROTS_OUTCOME_OUTCOME_H
#define ROTS_OUTCOME_OUTCOME_H

#include <cstddef>
#include <utility>
#include <variant>

namespace rots::outcome {

// Why an operation failed, grouped by what the caller can do about it.
enum class ErrorCategory {
    REJECTED, // A caller can correct the request.
    IO, // An external operation failed.
    CONTRACT // A programming invariant was violated.
};

// Holds either a successful value or the reason for failure; accessors return null for the absent
// side without throwing.
template <class Value, class Error>
class [[nodiscard]] Outcome {
public:
    // Transfer a successful result into the outcome.
    static Outcome success(Value value)
    {
        return Outcome(std::in_place_index<0>, std::move(value));
    }
    // Transfer the reason for failure into the outcome.
    static Outcome failure(Error error)
    {
        return Outcome(std::in_place_index<1>, std::move(error));
    }
    // True only for success.
    explicit operator bool() const noexcept { return result.index() == 0; }
    // Borrow the value, or null on failure.
    const Value* value() const& noexcept { return std::get_if<0>(&result); }
    // Borrow the reason, or null on success.
    const Error* error() const& noexcept { return std::get_if<1>(&result); }
    // Prevent borrowing a dangling pointer from a temporary Outcome.
    const Value* value() const&& = delete;
    const Error* error() const&& = delete;

private:
    // Builds the alternative at Index: 0 for success, 1 for failure.
    template <std::size_t Index, class Payload>
    Outcome(std::in_place_index_t<Index> index, Payload&& payload)
        : result(index, std::forward<Payload>(payload))
    {
    }

    // Index 0 holds the value and index 1 the error; the index tells them apart when both types are
    // the same.
    std::variant<Value, Error> result;
};

// A fallible operation with no payload on success.
using Status = Outcome<std::monostate, ErrorCategory>;

} // namespace rots::outcome

#endif
