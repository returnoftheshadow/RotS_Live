/* ban_persistence.h */

#ifndef BAN_PERSISTENCE_H
#define BAN_PERSISTENCE_H

struct ban_list_element;

// Keeps the list of banned sites.
class BanPersistence {
public:
    virtual ~BanPersistence() = default;

    // Sets <out_bans> to null, without freeing what it held, and then to the recorded bans, newest
    // first. The caller owns the entries and frees them with RELEASE.
    virtual void load(ban_list_element*& out_bans) = 0;

    // Makes <bans>, newest first, the whole record. Null records that no site is banned.
    virtual void save(const ban_list_element* bans) = 0;
};

#endif /* BAN_PERSISTENCE_H */
