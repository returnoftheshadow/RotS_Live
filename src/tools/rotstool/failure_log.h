#ifndef ROTS_ROTSTOOL_FAILURE_LOG_H
#define ROTS_ROTSTOOL_FAILURE_LOG_H

#include "import_outcome.h"
#include <array>
#include <cstddef>
#include <optional>
#include <type_traits>

namespace rotstool {

// Keeps an import's failures in fixed storage: the first CAPACITY of any kind, then the first
// later one of each publication kind (commit, rollback, cleanup, verification), so a long run of
// one kind cannot hide another. Counts the rest. Detail needs a Phase member named phase.
template <class Detail, std::size_t CAPACITY>
class FailureLog {
public:
    // Add a failure without allocating. error is the storage result behind it, if there was one.
    void append(const Detail& detail,
        std::optional<rots::storage_ports::StoreError> error = std::nullopt) noexcept
    {
        static_assert(std::is_nothrow_copy_constructible_v<Detail>);
        static_assert(std::is_nothrow_copy_assignable_v<Detail>);
        ++total;
        if (used < first.size()) {
            first[used++] = detail;
            return;
        }

        const std::optional<std::size_t> kind = publication_kind(detail.phase, error);
        if (kind && !reserved[*kind]) {
            reserved[*kind] = detail;
        }
    }

    // Count failures whose details the caller does not have.
    void count_omitted(std::size_t amount) noexcept { total += amount; }

    // Number of failures, kept or not.
    [[nodiscard]] std::size_t observed() const noexcept { return total; }

    // Number of failures each() does not visit.
    [[nodiscard]] std::size_t omitted() const noexcept
    {
        std::size_t kept = used;
        for (const std::optional<Detail>& detail : reserved) {
            if (detail) {
                ++kept;
            }
        }
        return total - kept;
    }

    // Call visit with every kept failure: the first ones in order, then the reserved ones.
    template <class Visit>
    void each(Visit visit) const
    {
        for (std::size_t index = 0; index < used; ++index) {
            visit(first[index]);
        }

        for (const std::optional<Detail>& detail : reserved) {
            if (detail) {
                visit(*detail);
            }
        }
    }

private:
    // Positions in reserved, in the order they are visited.
    static constexpr std::size_t COMMIT = 0;
    static constexpr std::size_t ROLLBACK = 1;
    static constexpr std::size_t CLEANUP = 2;
    static constexpr std::size_t VERIFICATION = 3;
    static constexpr std::size_t KIND_COUNT = 4;

    // Return the reserved position for a failure, or nullopt for one before publication began. A
    // failure to open or stage the batch counts as a commit failure.
    static std::optional<std::size_t> publication_kind(
        Phase phase, std::optional<rots::storage_ports::StoreError> error) noexcept
    {
        using rots::storage_ports::StoreError;
        if (phase == Phase::VERIFY) {
            return VERIFICATION;
        }

        if (phase != Phase::OPEN && phase != Phase::STAGE && phase != Phase::COMMIT) {
            return std::nullopt;
        }

        if (error == StoreError::RECOVERY_REQUIRED) {
            return ROLLBACK;
        }

        if (error == StoreError::CLEANUP_FAILED) {
            return CLEANUP;
        }
        return COMMIT;
    }

    std::array<Detail, CAPACITY> first { }; // First failures, in order.
    std::size_t used = 0; // Entries of first in use.
    std::array<std::optional<Detail>, KIND_COUNT> reserved { }; // By publication kind.
    std::size_t total = 0; // All failures, kept or not.
};

} // namespace rotstool

#endif
