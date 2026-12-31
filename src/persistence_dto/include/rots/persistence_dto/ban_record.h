#ifndef ROTS_PERSISTENCE_DTO_BAN_RECORD_H
#define ROTS_PERSISTENCE_DTO_BAN_RECORD_H

#include <cstdint>
#include <string>

namespace rots::persistence_dto {

// A single site restriction.
struct BanRecord {
    std::string site; // Text matched anywhere in the connecting host name.
    std::string actor; // Staff member who recorded it.

    // 1 blocks new characters, 2 all but approved characters, 3 every connection.
    std::int32_t level = 0;

    std::int64_t created_at = 0; // Unix seconds.
};

} // namespace rots::persistence_dto

#endif
