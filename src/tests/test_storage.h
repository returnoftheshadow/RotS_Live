/* test_storage.h */

#ifndef ROTS_TESTS_TEST_STORAGE_H
#define ROTS_TESTS_TEST_STORAGE_H

#include "../ban_persistence.h"
#include "../board_persistence.h"
#include "../current_file_storage.h"
#include "../kill_persistence.h"
#include "../mail_persistence.h"
#include "../storage_services.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <tuple>

namespace rots_tests {

template <typename Persistence>
class ScopedRedirect;

// Knows where one role's work goes, which a ScopedRedirect can change for a while.
template <typename Persistence>
class Forwarding : public Persistence {
protected:
    explicit Forwarding(Persistence& usual_destination)
        : destination(&usual_destination)
    {
    }

    [[nodiscard]] Persistence& target() const { return *destination; }

private:
    friend class ScopedRedirect<Persistence>;

    Persistence* destination; // Receives every call; never null.
};

// Hands every board to one destination.
class ForwardingBoards : public Forwarding<BoardPersistence> {
public:
    explicit ForwardingBoards(BoardPersistence& usual_destination)
        : Forwarding(usual_destination)
    {
    }

    void load(board_info_type& board) override { target().load(board); }
    void save(board_info_type& board) override { target().save(board); }
};

// Hands every letter, and every question about letters, to one destination.
class ForwardingMail : public Forwarding<MailPersistence> {
public:
    explicit ForwardingMail(MailPersistence& usual_destination)
        : Forwarding(usual_destination)
    {
    }

    [[nodiscard]] bool load() override { return target().load(); }
    [[nodiscard]] bool has_letter(const char* recipient) const override { return target().has_letter(recipient); }
    void deliver(const char* recipient, const MailLetter& letter) override { target().deliver(recipient, letter); }
    [[nodiscard]] std::optional<MailLetter> take_next(const char* recipient) override
    {
        return target().take_next(recipient);
    }
};

// Hands every player kill to one destination.
class ForwardingKills : public Forwarding<KillPersistence> {
public:
    explicit ForwardingKills(KillPersistence& usual_destination)
        : Forwarding(usual_destination)
    {
    }

    [[nodiscard]] int load() override { return target().load(); }
    int replace(const PKILL* kills, int count) override { return target().replace(kills, count); }
    void add(const PKILL* kills, int count) override { target().add(kills, count); }
};

// Hands the list of banned sites to one destination.
class ForwardingBans : public Forwarding<BanPersistence> {
public:
    explicit ForwardingBans(BanPersistence& usual_destination)
        : Forwarding(usual_destination)
    {
    }

    void load(ban_list_element*& out_bans) override { target().load(out_bans); }
    void save(const ban_list_element* bans) override { target().save(bans); }
};

// The storage of the unit-test program. The server's storage can be installed only once, so this
// object is installed, and tests change where it sends its work.
class ForwardingStorage {
public:
    [[nodiscard]] StorageServices services()
    {
        return { forwarding_boards, forwarding_mail, forwarding_kills, forwarding_bans };
    }

private:
    template <typename Persistence>
    friend class ScopedRedirect;

    // The object that forwards the role named by <Persistence>.
    template <typename Persistence>
    [[nodiscard]] Forwarding<Persistence>& role()
    {
        const std::tuple<Forwarding<BoardPersistence>&, Forwarding<MailPersistence>&,
            Forwarding<KillPersistence>&, Forwarding<BanPersistence>&>
            roles { forwarding_boards, forwarding_mail, forwarding_kills, forwarding_bans };
        return std::get<Forwarding<Persistence>&>(roles);
    }

    CurrentFileStorage current_files; // Where everything goes unless a test redirects it.
    // Each is lent to the game.
    ForwardingBoards forwarding_boards { current_files.services().boards }; // Bulletin boards.
    ForwardingMail forwarding_mail { current_files.services().mail }; // Letters.
    ForwardingKills forwarding_kills { current_files.services().kills }; // Player kills.
    ForwardingBans forwarding_bans { current_files.services().bans }; // Banned sites.
};

// The one object that gtest_main.cpp installs.
inline ForwardingStorage& forwarding_storage()
{
    static ForwardingStorage process_storage;
    return process_storage;
}

// The unit-test program's storage, except that <boards> keeps the boards.
[[nodiscard]] inline StorageServices services_with_boards(BoardPersistence& boards)
{
    const StorageServices usual = forwarding_storage().services();
    return { boards, usual.mail, usual.kills, usual.bans };
}

// Sends everything the game asks of one role to <destination> until the scope ends, then to where
// it went before. Scopes may nest.
template <typename Persistence>
class ScopedRedirect {
public:
    explicit ScopedRedirect(Persistence& destination)
        : forwarding(forwarding_storage().role<Persistence>())
        , previous(forwarding.destination)
    {
        forwarding.destination = &destination;
    }

    ~ScopedRedirect() { forwarding.destination = previous; }

    ScopedRedirect(const ScopedRedirect&) = delete;
    ScopedRedirect& operator=(const ScopedRedirect&) = delete;

private:
    Forwarding<Persistence>& forwarding; // The role this scope redirects.
    Persistence* previous; // Where its work went before this scope.
};

using ScopedBoardRedirect = ScopedRedirect<BoardPersistence>;
using ScopedMailRedirect = ScopedRedirect<MailPersistence>;
using ScopedKillRedirect = ScopedRedirect<KillPersistence>;
using ScopedBanRedirect = ScopedRedirect<BanPersistence>;

// Lies where one of the server's files in misc/ would be, so that a read, a write or a deletion
// shows. Enter an OperationalTestRoot before calling create().
class StandInFile {
public:
    void create(const std::string& file_path, const std::string& file_text)
    {
        path = file_path;
        text = file_text;
        std::ofstream output(path, std::ios::binary);
        output << text;
        output.close();
        ASSERT_TRUE(output) << path;
    }

    // Checks that the stand-in is as it was, and that no other file lies beside it.
    void expect_untouched() const
    {
        std::ifstream input(path, std::ios::binary);
        EXPECT_TRUE(input) << path << " is gone";
        const std::string found(std::istreambuf_iterator<char> { input }, { });
        EXPECT_EQ(found, text) << path << " changed although the storage only records";
        std::error_code error;
        std::filesystem::directory_iterator entry("misc", error);
        ASSERT_FALSE(error) << error.message();
        const std::ptrdiff_t file_count = std::distance(entry, std::filesystem::directory_iterator { });
        EXPECT_EQ(file_count, 1) << "Another file was left in misc/";
    }

private:
    std::string path; // Where the server's own file would be.
    std::string text; // What it holds until something touches it.
};

} // namespace rots_tests

#endif /* ROTS_TESTS_TEST_STORAGE_H */
