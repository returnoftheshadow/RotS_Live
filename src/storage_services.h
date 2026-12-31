/* storage_services.h */

#ifndef STORAGE_SERVICES_H
#define STORAGE_SERVICES_H

#include <optional>

class BanPersistence;
class BoardPersistence;
class KillPersistence;
class MailPersistence;

// Names the storage one running server uses. Each role is borrowed and must outlive the game.
struct StorageServices {
    BoardPersistence& boards;
    MailPersistence& mail;
    KillPersistence& kills;
    BanPersistence& bans;
};

// Holds the storage from its one installation on. Installing twice, or asking for the storage
// before it is installed, logs a SYSERR and ends the process with status 1.
class InstalledStorage {
public:
    // Keeps a copy of <services>, which may be a temporary.
    void install(const StorageServices& services);
    [[nodiscard]] const StorageServices& get() const;

private:
    // What the process saves with; empty until install().
    std::optional<StorageServices> installed;
};

// Sets the storage for the rest of the process. Call once, before the world boots.
void install_storage(const StorageServices& services);

// The storage that install_storage() set. The older code saves and loads through it, because
// commands and combat have no parameter to receive it by.
[[nodiscard]] const StorageServices& storage();

#endif /* STORAGE_SERVICES_H */
