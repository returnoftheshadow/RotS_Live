#include "rots/storage_fs/ban_files.h"
#include "operational_files.h"
#include "rots/persistence_codec/ban_codec.h"
#include <string_view>

namespace rots::storage_fs {
namespace {
    constexpr std::string_view KEY = "badsites.json";
}

BanFiles::BanFiles(AtomicFileStore& backend, std::size_t limit, WriteOptions policy)
    : files(backend)
    , max_bytes(limit)
    , options(policy)
{
}

storage_ports::StoreResult<BanFiles::Records> BanFiles::load_bans() const
{
    return detail::load_records<Records>(files, KEY, max_bytes, persistence_codec::decode_bans);
}

storage_ports::StoreStatus BanFiles::save_bans(
    storage_ports::TransactionGuard& batch, const Records& records)
{
    return detail::stage_records(files, batch, KEY, records, max_bytes, options,
        persistence_codec::encode_bans);
}

} // namespace rots::storage_fs
