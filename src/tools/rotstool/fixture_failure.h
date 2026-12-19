#ifndef FIXTURE_FAILURE_H
#define FIXTURE_FAILURE_H

#include <string>

// Keeps the primary refusal separate from any cleanup warning.
struct FixtureFailure {
    std::string stage;    // Fixed operation label for triage.
    std::string item;     // Safe field name or record ordinal.
    std::string reason;   // Sanitized primary cause.
    std::string recovery; // Separate cleanup advice, empty after complete rollback.
};

#endif /* FIXTURE_FAILURE_H */
