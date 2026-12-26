#include "rots/storage_fs/pkill_files.h"
#include "operational_files.h"
#include "rots/staff_codecs/kill_codec.h"
#include <string_view>

namespace rots::storage_fs {
namespace {
    constexpr std::string_view KEY = "pklist.json";
}

PkillFiles::PkillFiles(AtomicFileStore& backend, std::size_t limit, WriteOptions policy)
    : files(backend)
    , max_bytes(limit)
    , options(policy)
{
}

storage_ports::StoreResult<PkillFiles::Records> PkillFiles::load_kills() const
{
    return detail::load_records<Records>(files, KEY, max_bytes, staff_codecs::decode_kills);
}

storage_ports::StoreStatus PkillFiles::save_kills(
    storage_ports::TransactionGuard& batch, const Records& records)
{
    return detail::stage_records(files, batch, KEY, records, max_bytes, options,
        staff_codecs::encode_kills);
}

} // namespace rots::storage_fs
