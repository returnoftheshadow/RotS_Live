#include "storage_services.h"

#include "utils.h"

#include <cstdlib>

namespace {

// The one storage of this process. Only install_storage() sets it, and nothing replaces it.
InstalledStorage process_storage;

} // namespace

void InstalledStorage::install(const StorageServices& services)
{
    if (installed.has_value()) {
        log("SYSERR: install_storage: the storage is already installed.");
        std::exit(EXIT_FAILURE);
    }
    installed.emplace(services);
}

const StorageServices& InstalledStorage::get() const
{
    if (!installed.has_value()) {
        log("SYSERR: storage: no storage is installed.");
        std::exit(EXIT_FAILURE);
    }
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
