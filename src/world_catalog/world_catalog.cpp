#include "rots/world_catalog/world_catalog.h"

namespace rots::world_catalog {
using namespace domain_ids;
namespace {
    // Returns the slot in 0..upper whose number is requested, or -1. Uses the server's midpoint, so
    // a duplicated number resolves to the same slot as in real_room and its siblings.
    template <class NumberAt>
    int resolve(int requested, int upper, NumberAt number_at)
    {
        int lower = 0;
        while (lower <= upper) {
            const int middle = lower + (upper - lower) / 2;
            const int candidate = number_at(middle);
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
    const int requested = number.value();
    const int upper = static_cast<int>(data.objects.size()) - 1;
    return resolve(requested, upper, [this](int index) -> int {
        return data.objects[index].number.value();
    });
}

int WorldCatalog::mobile_index(MobVnum number) const
{
    const int requested = number.value();
    const int upper = static_cast<int>(data.mobiles.size()) - 1;
    return resolve(requested, upper, [this](int index) -> int {
        return data.mobiles[index].number.value();
    });
}

RoomRnum WorldCatalog::resolve_load_room(RoomVnum number) const
{
    // The dummy room the server keeps after the last real one takes part in the search.
    const int requested = number.value();
    const int upper = static_cast<int>(data.rooms.size());
    const int result = resolve(requested, upper, [this](int index) -> int {
        constexpr int EXTENSION_HEAD = 100000; // EXTENSION_ROOM_HEAD, the dummy room's number.
        if (static_cast<std::size_t>(index) == data.rooms.size()) {
            return EXTENSION_HEAD;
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
