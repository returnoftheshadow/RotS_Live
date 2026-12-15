#pragma once

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// Durable character identity and progression without live entity pointers.
struct CharacterRecord {
    // Progress in one profession.
    struct Profession {
        std::int32_t level = 0; // Attained rank.
        std::int32_t points = 0; // Allocated profession points.
        std::int64_t experience = 0; // Accumulated experience.
    };

    std::uint32_t schema_version = 1; // Character JSON revision.
    domain_ids::PersistentId persistent_id { 0u }; // Zero until assigned.
    std::string name; // Roster name.
    std::string title; // Display title.
    std::string description; // Authored description.
    domain_ids::RoomVnum load_room { -1 }; // Authored entry room or unresolved sentinel.
    std::int32_t race = 0; // Playable race code.
    std::int32_t level = 0; // Overall level.
    std::int64_t last_logon = 0; // Unix seconds.
    std::vector<Profession> professions; // In profession table order.
    std::vector<std::int32_t> skills; // Knowledge by saved skill number.
};

} // namespace rots::persistence_dto
