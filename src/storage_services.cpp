#include "storage_services.h"

namespace {

// The one storage of this process. Only install_storage() sets it, and nothing replaces it.
InstalledStorage process_storage;

} // namespace

void InstalledStorage::install(const StorageServices& services)
{
    installed.emplace(services);
}

const StorageServices& InstalledStorage::get() const
{
    return *installed;
}

void install_storage(const StorageServices& services)
{
    process_storage.install(services);
}

const StorageServices& storage()
{
    return process_storage.get();
}
