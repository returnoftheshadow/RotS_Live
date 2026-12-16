#include "rots/world_catalog/world_catalog.h"

namespace rots::world_catalog {
using namespace domain_ids;
namespace {
    // Match the original midpoint and inclusive upper bound. Sorting or keeping
    // just one slot per key would change which duplicate an exit reaches.
    template <class Number>
    int resolve(int requested, int upper, Number number)
    {
        int lower = 0;
        while (lower <= upper) {
            const int middle = lower + (upper - lower) / 2;
            const int candidate = number(middle);
            if (candidate == requested) {
                return middle;
            }
            if (candidate > requested) {
                upper = middle - 1;
            } else {
                lower = middle + 1;
            }
        }
        return -1;
    }
} // namespace

int WorldCatalog::object_index(ObjVnum number) const
{
    return resolve(number.value(), static_cast<int>(data.objects.size()) - 1, [this](int index) -> int { return data.objects[index].number.value(); });
}

int WorldCatalog::mobile_index(MobVnum number) const
{
    return resolve(number.value(), static_cast<int>(data.mobiles.size()) - 1, [this](int index) -> int { return data.mobiles[index].number.value(); });
}

RoomRnum WorldCatalog::resolve_load_room(RoomVnum number) const
{
    const auto result = resolve(number.value(), static_cast<int>(data.rooms.size()), [this](int index) -> int {
        constexpr int extension_head = 100000;
        if (static_cast<std::size_t>(index) == data.rooms.size()) {
            return extension_head;
        }
        return data.rooms[index].definition.number.value();
    });
    return RoomRnum { result };
}

const persistence_dto::WorldMobDef* WorldCatalog::find_mobile(MobVnum number) const
{
    const int index = mobile_index(number);
    if (index < 0) {
        return nullptr;
    }
    return &data.mobiles[index];
}

const persistence_dto::WorldObjDef* WorldCatalog::find_object(ObjVnum number) const
{
    const int index = object_index(number);
    if (index < 0) {
        return nullptr;
    }
    return &data.objects[index];
}
} // namespace rots::world_catalog
