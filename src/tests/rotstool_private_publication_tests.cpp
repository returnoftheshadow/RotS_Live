#include "fixture_lib_writer.h"
#include "private_publication.h"

#include "account_management.h"
#include "rots/persistence_codec/player_codec.h"
#include "structs.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace rotstool::publication;
namespace dto = rots::persistence_dto;
namespace codec = rots::persistence_codec;
namespace domain = rots::account_domain;
using FixturePublicationResult = rots::outcome::Outcome<FixturePublication, FixtureFailure>;

constexpr std::int64_t TEST_NOW = 1700000000;
constexpr const char *TEST_EMAIL = "storage-probe@example.com";
constexpr const char *TEST_PASSWORD = "Secret1Password";
constexpr const char *TEST_HASH = "FAKE_HASH_MARKER_NEVER_LEAK";
constexpr const char *TEST_SALT = "FAKE_SALT_MARKER";

// Portable temporary directory RAII guard using standard C++ filesystem only.
class TempDirGuard {
  public:
    explicit TempDirGuard(std::string_view prefix) {
        std::error_code error;
        const fs::path base = fs::temp_directory_path(error);
        EXPECT_FALSE(error) << error.message();
        for (std::size_t attempt = 0; attempt < 64; ++attempt) {
            const fs::path candidate =
                base / (std::string(prefix) + "-" + std::to_string(counter++) + "-" +
                        std::to_string(attempt));
            error.clear();
            if (fs::create_directory(candidate, error) && !error) {
                error.clear();
                fs::permissions(candidate, fs::perms::owner_all, fs::perm_options::replace, error);
                EXPECT_FALSE(error) << error.message();
                path_ = candidate;
                return;
            }
        }
        ADD_FAILURE() << "Could not create temporary directory under " << base;
    }

    ~TempDirGuard() {
        if (!path_.empty()) {
            std::error_code error;
            fs::remove_all(path_, error);
        }
    }

    TempDirGuard(const TempDirGuard &) = delete;
    TempDirGuard &operator=(const TempDirGuard &) = delete;

    const fs::path &path() const noexcept { return path_; }

  private:
    static inline std::uint64_t counter = 1;
    fs::path path_;
};

// Portable working-directory guard using standard C++ filesystem only.
class CwdGuard {
  public:
    explicit CwdGuard(const fs::path &target) {
        std::error_code error;
        saved_ = fs::current_path(error);
        EXPECT_FALSE(error) << error.message();
        fs::current_path(target, error);
        changed_ = !error;
        EXPECT_FALSE(error) << error.message();
    }

    ~CwdGuard() {
        if (changed_) {
            std::error_code error;
            fs::current_path(saved_, error);
        }
    }

    CwdGuard(const CwdGuard &) = delete;
    CwdGuard &operator=(const CwdGuard &) = delete;

    const fs::path &saved() const noexcept { return saved_; }

  private:
    fs::path saved_;
    bool changed_ = false;
};

// Deterministic test hasher with distinct canary markers for redaction checks.
class FakePasswordHasher final : public domain::PasswordHasher {
  public:
    bool fail_hash = false;

    std::optional<domain::HashedSecret> hash(std::string_view) override {
        if (fail_hash) {
            return std::nullopt;
        }
        return domain::HashedSecret{TEST_HASH, TEST_SALT};
    }

    bool matches(std::string_view secret, std::string_view stored_hash) override {
        return secret == TEST_PASSWORD && stored_hash == TEST_HASH;
    }
};

// Delegating PublicationOps wrapper allowing targeted failure/race injection.
class FaultingOps final : public PublicationOps {
  public:
    std::function<bool(const fs::path &, std::error_code &)> on_create_directory;
    std::function<void(const fs::path &, fs::perms, std::error_code &)> on_set_permissions;
    std::function<fs::file_status(const fs::path &, std::error_code &)> on_symlink_status;
    std::function<void(const fs::path &, const fs::path &, std::error_code &)> on_create_hard_link;
    std::function<bool(const fs::path &, const fs::path &, std::error_code &)> on_equivalent;
    std::function<bool(const fs::path &, std::error_code &)> on_remove;
    std::function<bool(const fs::path &, std::error_code &)> on_is_empty_directory;
    std::function<bool(const fs::path &, std::string_view, fs::perms, std::error_code &)>
        on_write_regular_file;

    bool create_directory(const fs::path &path,
                          std::error_code &out_error) const noexcept override {
        if (on_create_directory) {
            return on_create_directory(path, out_error);
        }
        return PublicationOps::create_directory(path, out_error);
    }

    void set_permissions(const fs::path &path, fs::perms mode,
                         std::error_code &out_error) const noexcept override {
        if (on_set_permissions) {
            on_set_permissions(path, mode, out_error);
            return;
        }
        PublicationOps::set_permissions(path, mode, out_error);
    }

    fs::file_status symlink_status(const fs::path &path,
                                   std::error_code &out_error) const noexcept override {
        if (on_symlink_status) {
            return on_symlink_status(path, out_error);
        }
        return PublicationOps::symlink_status(path, out_error);
    }

    void create_hard_link(const fs::path &target, const fs::path &link_path,
                          std::error_code &out_error) const noexcept override {
        if (on_create_hard_link) {
            on_create_hard_link(target, link_path, out_error);
            return;
        }
        PublicationOps::create_hard_link(target, link_path, out_error);
    }

    bool equivalent(const fs::path &first, const fs::path &second,
                    std::error_code &out_error) const noexcept override {
        if (on_equivalent) {
            return on_equivalent(first, second, out_error);
        }
        return PublicationOps::equivalent(first, second, out_error);
    }

    bool remove(const fs::path &path, std::error_code &out_error) const noexcept override {
        if (on_remove) {
            return on_remove(path, out_error);
        }
        return PublicationOps::remove(path, out_error);
    }

    bool is_empty_directory(const fs::path &path,
                            std::error_code &out_error) const noexcept override {
        if (on_is_empty_directory) {
            return on_is_empty_directory(path, out_error);
        }
        return PublicationOps::is_empty_directory(path, out_error);
    }

    bool write_regular_file(const fs::path &path, std::string_view bytes, fs::perms mode,
                            std::error_code &out_error) const noexcept override {
        if (on_write_regular_file) {
            return on_write_regular_file(path, bytes, mode, out_error);
        }
        return PublicationOps::write_regular_file(path, bytes, mode, out_error);
    }
};

std::string read_text(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

void write_text(const fs::path &path, std::string_view content) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(output.is_open()) << path;
    output.write(content.data(), static_cast<std::streamsize>(content.size()));
    output.close();
    ASSERT_TRUE(output.good()) << path;
}

std::set<std::string> list_names(const fs::path &directory) {
    std::set<std::string> names;
    std::error_code error;
    for (const fs::directory_entry &entry : fs::directory_iterator(directory, error)) {
        names.insert(entry.path().filename().string());
    }
    EXPECT_FALSE(error) << error.message();
    return names;
}

dto::CharacterRecord make_sample_record(std::string_view name, std::int32_t level) {
    dto::CharacterRecord record;
    record.schema_version = 1;
    record.name = std::string(name);
    record.race = 0;
    record.sex = 1;
    record.level = level;
    record.load_room = rots::domain_ids::RoomVnum{1101};
    record.last_logon = TEST_NOW;
    record.tactics = 3;
    record.shooting = 2;
    record.casting = 2;
    record.rolled_abilities = {12, 12, 12, 12, 12, 12, 20, 20, 50};
    record.temporary_abilities = {12, 12, 12, 12, 12, 12, 20, 20, 50};
    record.points.bodypart_hit = std::vector<std::int32_t>(11, 100);
    return record;
}

FixtureAccountInput make_sample_input(std::string_view email = TEST_EMAIL) {
    FixtureAccountInput input;
    input.email = std::string(email);
    input.password = TEST_PASSWORD;
    input.characters.push_back({make_sample_record("Alaric", 10), {{71, 80}, {39, 25}}});
    input.characters.push_back({make_sample_record("Brina", 12), {}});
    return input;
}

void expect_no_secret_leak(const std::string &text) {
    EXPECT_EQ(text.find(TEST_PASSWORD), std::string::npos) << text;
    EXPECT_EQ(text.find(TEST_HASH), std::string::npos) << text;
    EXPECT_EQ(text.find(TEST_SALT), std::string::npos) << text;
    EXPECT_EQ(text.find(TEST_EMAIL), std::string::npos) << text;
    EXPECT_EQ(text.find("Alaric"), std::string::npos) << text;
    EXPECT_EQ(text.find("alaric"), std::string::npos) << text;
    EXPECT_EQ(text.find("Brina"), std::string::npos) << text;
    EXPECT_EQ(text.find("brina"), std::string::npos) << text;
}

} // namespace

TEST(PrivatePublicationTests, ValidateBoundaryAcceptsPrivateDirectoryBelowSharedTemp) {
    TempDirGuard root("priv-pub-boundary");
    std::error_code error;
    const fs::file_status status = fs::symlink_status(root.path(), error);
    ASSERT_FALSE(error) << error.message();
    if (status.permissions() != fs::perms::owner_all) {
        GTEST_SKIP() << "Platform did not apply 0700 permissions on temp directory";
    }

    const rots::outcome::Outcome<fs::path, PublicationError> checked_default =
        validate_directory_boundary(root.path(), PublicationOps::system(), false);
    ASSERT_TRUE(checked_default) << checked_default.error()->reason;
    const rots::outcome::Outcome<fs::path, PublicationError> checked_strict =
        validate_directory_boundary(root.path(), PublicationOps::system(), true);
    ASSERT_TRUE(checked_strict) << checked_strict.error()->reason;
}

TEST(PrivatePublicationTests, ValidateBoundaryRejectsSymlinksAndUnsafePermissions) {
    TempDirGuard root("priv-pub-symlink");
    const fs::path real_dir = root.path() / "real";
    const fs::path sub_dir = real_dir / "sub";
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(sub_dir, error)) << error.message();
    const fs::path link_dir = root.path() / "link";
    fs::create_directory_symlink(real_dir, link_dir, error);
    ASSERT_FALSE(error) << error.message();

    // Boundary symlink itself is rejected; symlinked ancestor above boundary resolves canonically.
    EXPECT_FALSE(validate_directory_boundary(link_dir, PublicationOps::system(), false));
    const rots::outcome::Outcome<fs::path, PublicationError> via_ancestor_link =
        validate_directory_boundary(link_dir / "sub", PublicationOps::system(), false);
    ASSERT_TRUE(via_ancestor_link) << via_ancestor_link.error()->reason;
    const fs::path expected_canonical = fs::weakly_canonical(sub_dir, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_EQ(*via_ancestor_link.value(), expected_canonical);
    // Traversal through symlink/.. is still rejected.
    EXPECT_FALSE(validate_directory_boundary(link_dir / "..", PublicationOps::system(), false));

    const fs::path canonical_real = fs::weakly_canonical(real_dir, error);
    ASSERT_FALSE(error) << error.message();

    bool world_writable_hit = false;
    FaultingOps world_writable;
    world_writable.on_symlink_status = [&](const fs::path &p, std::error_code &ec) {
        ec.clear();
        if (p == canonical_real) {
            world_writable_hit = true;
            return fs::file_status(fs::file_type::directory,
                                   fs::perms::owner_all | fs::perms::others_write);
        }
        return PublicationOps::system().symlink_status(p, ec);
    };
    EXPECT_FALSE(validate_directory_boundary(real_dir, world_writable, false));
    EXPECT_TRUE(world_writable_hit);

    bool unknown_perms_hit = false;
    FaultingOps unknown_perms;
    unknown_perms.on_symlink_status = [&](const fs::path &p, std::error_code &ec) {
        ec.clear();
        if (p == canonical_real) {
            unknown_perms_hit = true;
            return fs::file_status(fs::file_type::directory, fs::perms::unknown);
        }
        return PublicationOps::system().symlink_status(p, ec);
    };
    EXPECT_FALSE(validate_directory_boundary(real_dir, unknown_perms, false));
    EXPECT_TRUE(unknown_perms_hit);

    bool group_readable_hit = false;
    FaultingOps group_readable;
    group_readable.on_symlink_status = [&](const fs::path &p, std::error_code &ec) {
        ec.clear();
        if (p == canonical_real) {
            group_readable_hit = true;
            return fs::file_status(fs::file_type::directory, fs::perms::owner_all |
                                                                 fs::perms::group_read |
                                                                 fs::perms::group_exec);
        }
        return PublicationOps::system().symlink_status(p, ec);
    };
    EXPECT_TRUE(validate_directory_boundary(real_dir, group_readable, false));
    EXPECT_FALSE(validate_directory_boundary(real_dir, group_readable, true));
    EXPECT_TRUE(group_readable_hit);

    // Injecting symlink, permission error, and missing status via ops must reject even on a
    // non-canonical path under a symlinked ancestor.
    bool injected_symlink_hit = false;
    FaultingOps injected_symlink;
    injected_symlink.on_symlink_status = [&](const fs::path &path,
                                             std::error_code &out_error) -> fs::file_status {
        out_error.clear();
        if (path == expected_canonical) {
            injected_symlink_hit = true;
            return fs::file_status(fs::file_type::symlink);
        }
        const PublicationOps &system_ops = PublicationOps::system();
        return system_ops.symlink_status(path, out_error);
    };
    EXPECT_FALSE(validate_directory_boundary(link_dir / "sub", injected_symlink, false));
    EXPECT_TRUE(injected_symlink_hit);

    bool injected_eacces_hit = false;
    FaultingOps injected_eacces;
    injected_eacces.on_symlink_status = [&](const fs::path &path,
                                            std::error_code &out_error) -> fs::file_status {
        out_error.clear();
        if (path == expected_canonical) {
            injected_eacces_hit = true;
            out_error = std::make_error_code(std::errc::permission_denied);
            return fs::file_status(fs::file_type::unknown);
        }
        const PublicationOps &system_ops = PublicationOps::system();
        return system_ops.symlink_status(path, out_error);
    };
    EXPECT_FALSE(validate_directory_boundary(link_dir / "sub", injected_eacces, false));
    EXPECT_TRUE(injected_eacces_hit);

    bool injected_missing_hit = false;
    FaultingOps injected_missing;
    injected_missing.on_symlink_status = [&](const fs::path &path,
                                             std::error_code &out_error) -> fs::file_status {
        out_error.clear();
        if (path == expected_canonical) {
            injected_missing_hit = true;
            out_error = std::make_error_code(std::errc::no_such_file_or_directory);
            return fs::file_status(fs::file_type::not_found);
        }
        const PublicationOps &system_ops = PublicationOps::system();
        return system_ops.symlink_status(path, out_error);
    };
    EXPECT_FALSE(validate_directory_boundary(link_dir / "sub", injected_missing, false));
    EXPECT_TRUE(injected_missing_hit);
}

TEST(PrivatePublicationTests,
     ReserveAndClaimFailClosedWhenCreateDirectoryReturnsFalseWithoutError) {
    TempDirGuard root("priv-pub-false-create");
    FaultingOps ops;
    ops.on_create_directory = [](const fs::path &, std::error_code &ec) {
        ec.clear();
        return false;
    };

    PrivateStaging staging;
    const rots::outcome::Outcome<std::monostate, PublicationError> reserved = staging.reserve(root.path(), ops);
    ASSERT_FALSE(reserved);
    EXPECT_EQ(reserved.error()->action, "stage_reserve");
    EXPECT_TRUE(list_names(root.path()).empty());

    PrivateStaging claim_staging;
    ASSERT_TRUE(claim_staging.reserve(root.path(), PublicationOps::system()));
    // Claim failure via a pre-existing empty dir is covered directly too; here verify
    // create_directory returning false with clear error_code on claim_directory.
    FaultingOps claim_false_ops;
    int call_count = 0;
    claim_false_ops.on_create_directory = [&](const fs::path &p, std::error_code &ec) {
        ++call_count;
        if (call_count == 1) {
            return PublicationOps::system().create_directory(p, ec);
        }
        ec.clear();
        return false;
    };
    PrivateStaging claim_fail;
    ASSERT_TRUE(claim_fail.reserve(root.path(), claim_false_ops));
    const rots::outcome::Outcome<std::monostate, PublicationError> claimed = claim_fail.claim_directory(root.path() / "dest");
    ASSERT_FALSE(claimed);
    EXPECT_EQ(claimed.error()->action, "claim");
    EXPECT_TRUE(claim_fail.rollback().clean);
}

TEST(PrivatePublicationTests, StreamPreparedFileSealAndPublishSupportsSingleFileFlow) {
    TempDirGuard root("priv-pub-single");
    PrivateStaging staging;
    ASSERT_TRUE(staging.reserve(root.path(), PublicationOps::system()));
    EXPECT_EQ(staging.safe_locator().find(".rots-stage-"), 0u);

    const rots::outcome::Outcome<fs::path, PublicationError> prepared = staging.prepare_file("catalog.html");
    ASSERT_TRUE(prepared) << prepared.error()->reason;
    write_text(*prepared.value(), "<html><body>ok</body></html>\n");
    ASSERT_TRUE(staging.seal_file("catalog.html"));

    const fs::path output_file = root.path() / "objects.html";
    ASSERT_TRUE(staging.publish_file("catalog.html", output_file));
    EXPECT_EQ(read_text(output_file), "<html><body>ok</body></html>\n");

    const CleanupReport cleaned = staging.cleanup_staging();
    EXPECT_TRUE(cleaned.clean);
    EXPECT_EQ(list_names(root.path()), std::set<std::string>{"objects.html"});
}

TEST(PrivatePublicationTests, ReadBackReturnsBytesOnlyWhileThePublishedFileIsStillOurs)
{
    TempDirGuard root("priv-pub-read-back");
    PrivateStaging staging;
    ASSERT_TRUE(staging.reserve(root.path(), PublicationOps::system(), ".rots-custom-"));
    EXPECT_EQ(staging.safe_locator().find(".rots-custom-"), 0u);
    ASSERT_TRUE(staging.stage_file("entry-1", "owned data"));
    const fs::path output = root.path() / "output.html";

    const rots::outcome::Outcome<std::string, PublicationError> unpublished = staging.read_back(output);
    ASSERT_FALSE(unpublished);
    EXPECT_EQ(unpublished.error()->action, READBACK_REPLACED);

    ASSERT_TRUE(staging.publish_file("entry-1", output));
    const rots::outcome::Outcome<std::string, PublicationError> ours = staging.read_back(output);
    ASSERT_TRUE(ours) << ours.error()->reason;
    EXPECT_EQ(*ours.value(), "owned data");

    std::error_code error;
    ASSERT_TRUE(fs::remove(output, error)) << error.message();
    const rots::outcome::Outcome<std::string, PublicationError> gone = staging.read_back(output);
    ASSERT_FALSE(gone);
    EXPECT_EQ(gone.error()->action, READBACK_REPLACED);

    write_text(output, "owned data");
    const rots::outcome::Outcome<std::string, PublicationError> rival = staging.read_back(output);
    ASSERT_FALSE(rival);
    EXPECT_EQ(rival.error()->action, READBACK_REPLACED);

    const CleanupReport rolled = staging.rollback();
    EXPECT_TRUE(rolled.output_not_ours);
    EXPECT_FALSE(rolled.output_left);
    EXPECT_FALSE(rolled.staging_left);
    EXPECT_EQ(list_names(root.path()), std::set<std::string> { "output.html" });
}

TEST(PrivatePublicationTests, PublishRefusesRivalAndUnsupportedHardLinksWithoutFallback) {
    TempDirGuard root("priv-pub-rival");
    const fs::path rival = root.path() / "objects.html";
    write_text(rival, "existing rival");

    PrivateStaging staging;
    ASSERT_TRUE(staging.reserve(root.path(), PublicationOps::system()));
    ASSERT_TRUE(staging.stage_file("entry-1", "new bytes"));

    const rots::outcome::Outcome<std::monostate, PublicationError> collided = staging.publish_file("entry-1", rival);
    ASSERT_FALSE(collided);
    EXPECT_EQ(collided.error()->action, "publish");
    EXPECT_EQ(read_text(rival), "existing rival");
    const CleanupReport rolled = staging.rollback();
    EXPECT_TRUE(rolled.clean);
    EXPECT_EQ(read_text(rival), "existing rival");

    FaultingOps no_links;
    no_links.on_create_hard_link = [](const fs::path &, const fs::path &, std::error_code &ec) {
        ec = std::make_error_code(std::errc::operation_not_supported);
    };
    PrivateStaging unsupported;
    ASSERT_TRUE(unsupported.reserve(root.path(), no_links));
    ASSERT_TRUE(unsupported.stage_file("entry-1", "new bytes"));
    const fs::path fresh = root.path() / "fresh.html";
    const rots::outcome::Outcome<std::monostate, PublicationError> failed = unsupported.publish_file("entry-1", fresh);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error()->action, "publish");
    std::error_code error;
    EXPECT_FALSE(fs::exists(fresh, error));
    EXPECT_TRUE(unsupported.rollback().clean);
}

// A path that is a regular file and opens, but whose first read fails. Standard C++ cannot make a
// read fail, so this names a Linux file: address 0 of a process's own memory is never mapped.
fs::path unreadable_regular_file()
{
    return "/proc/self/mem";
}

TEST(PrivatePublicationTests, ReadRegularFileReportsAFailedRead)
{
    const fs::path unreadable = unreadable_regular_file();
    std::error_code error;
    if (!fs::is_regular_file(unreadable, error)) {
        GTEST_SKIP() << "This system has no " << unreadable;
    }
    std::string bytes = "earlier";
    const bool succeeded = PublicationOps::system().read_regular_file(unreadable, bytes, error);
    EXPECT_FALSE(succeeded);
    EXPECT_TRUE(error);
    EXPECT_TRUE(bytes.empty());
}

TEST(PrivatePublicationTests, RollbackReportsAPublishedFileThatIsGone)
{
    TempDirGuard root("priv-pub-missing");
    PrivateStaging staging;
    ASSERT_TRUE(staging.reserve(root.path(), PublicationOps::system()));
    ASSERT_TRUE(staging.stage_file("entry-1", "owned data"));
    const fs::path output = root.path() / "output.html";
    ASSERT_TRUE(staging.publish_file("entry-1", output));
    std::error_code error;
    ASSERT_TRUE(fs::remove(output, error)) << error.message();

    const CleanupReport rolled = staging.rollback();
    EXPECT_FALSE(rolled.clean);
    EXPECT_TRUE(rolled.output_not_ours);
    EXPECT_FALSE(rolled.output_left);
    EXPECT_FALSE(rolled.staging_left);
    EXPECT_EQ(rolled.residue, std::vector<std::string> { "Published file #1 is gone" });
    const std::string advice = format_recovery_advice(rolled);
    EXPECT_NE(advice.find("Published file #1 is gone"), std::string::npos) << advice;
    EXPECT_TRUE(list_names(root.path()).empty());
}

TEST(PrivatePublicationTests, RollbackStopsOnReplacedLeafAndUnexpectedDirectoryContents) {
    TempDirGuard root("priv-pub-replaced");
    const fs::path claimed = root.path() / "dest";
    PrivateStaging staging;
    ASSERT_TRUE(staging.reserve(root.path(), PublicationOps::system()));
    ASSERT_TRUE(staging.stage_file("entry-1", "owned data"));
    ASSERT_TRUE(staging.claim_directory(claimed));
    const fs::path published = claimed / "file.json";
    ASSERT_TRUE(staging.publish_file("entry-1", published));

    // Replace published leaf with a distinct file before rollback.
    std::error_code error;
    ASSERT_TRUE(fs::remove(published, error)) << error.message();
    write_text(published, "foreign replacement");

    const CleanupReport rolled = staging.rollback();
    EXPECT_FALSE(rolled.clean);
    EXPECT_FALSE(rolled.residue.empty());
    EXPECT_EQ(read_text(published), "foreign replacement");
    EXPECT_TRUE(fs::is_directory(claimed, error));
}

TEST(FixtureStorageOfflineTests, ReserveIdRangeHandlesIntMaxWithoutOverflow) {
    constexpr std::int64_t max_id = std::numeric_limits<std::int32_t>::max();
    EXPECT_FALSE(reserve_fixture_id_range(0, 0));

    const rots::outcome::Outcome<std::int64_t, FixtureFailure> at_edge = reserve_fixture_id_range(max_id - 1, 1);
    ASSERT_TRUE(at_edge) << at_edge.error()->reason;
    EXPECT_EQ(*at_edge.value(), max_id);

    EXPECT_FALSE(reserve_fixture_id_range(max_id - 1, 2));
    EXPECT_FALSE(reserve_fixture_id_range(max_id, 1));
    EXPECT_FALSE(reserve_fixture_id_range(std::numeric_limits<std::int64_t>::max(), 1));
}

TEST(FixtureStorageOfflineTests, PublishWritesServerReadableFilesWithDecoyLibAndUnchangedCwd) {
    TempDirGuard workspace("fixture-f8-roundtrip");
    const fs::path decoy_lib = workspace.path() / "lib";
    const fs::path target_lib = workspace.path() / "target-lib";
    std::error_code error;
    ASSERT_TRUE(fs::create_directory(decoy_lib, error)) << error.message();
    ASSERT_TRUE(fs::create_directory(target_lib, error)) << error.message();

    CwdGuard cwd(workspace.path());
    const FixtureAccountInput input = make_sample_input();
    const FixturePublicationResult result = publish_fixture_account(input, target_lib, TEST_NOW);
    ASSERT_TRUE(result) << result.error()->stage << ": " << result.error()->reason;
    EXPECT_FALSE(result.value()->cleanup_warning.has_value());
    EXPECT_EQ(fs::current_path(error), workspace.path());
    EXPECT_TRUE(list_names(decoy_lib).empty());

    ASSERT_EQ(result.value()->characters.size(), 2u);
    EXPECT_EQ(result.value()->characters[0].name, "Alaric");
    EXPECT_EQ(result.value()->characters[0].idnum, FIRST_FIXTURE_IDNUM);
    EXPECT_EQ(result.value()->characters[1].name, "Brina");
    EXPECT_EQ(result.value()->characters[1].idnum, FIRST_FIXTURE_IDNUM + 1);

    // Read every written artifact back with the current server's readers.
    account::AccountData stored_account;
    std::string read_error;
    ASSERT_TRUE(account::read_account_file_by_email(target_lib.string(), TEST_EMAIL,
                                                    &stored_account, &read_error))
        << read_error;
    EXPECT_TRUE(stored_account.email_verified);
    EXPECT_EQ(stored_account.email_verified_by, "rotstool");
    EXPECT_TRUE(account::verify_password(TEST_PASSWORD, stored_account.password_hash));
    EXPECT_FALSE(account::verify_password("Wrong1Password", stored_account.password_hash));
    EXPECT_EQ(stored_account.characters, (std::vector<std::string>{"alaric", "brina"}));

    for (std::size_t index = 0; index < 2; ++index) {
        const WrittenFixtureCharacter &row = result.value()->characters[index];
        char_file_u stored_char{};
        ASSERT_TRUE(account::read_account_character_file(
            target_lib.string(), stored_account.account_name, row.name, &stored_char, &read_error))
            << read_error;
        EXPECT_EQ(stored_char.specials2.idnum, row.idnum);
        EXPECT_EQ(stored_char.last_logon, TEST_NOW);

        std::string obj_bytes;
        ASSERT_TRUE(account::read_account_object_file(
            target_lib.string(), stored_account.account_name, row.name, &obj_bytes, &read_error))
            << read_error;
        std::vector<exploit_record> exploits;
        ASSERT_TRUE(account::read_account_exploit_file(
            target_lib.string(), stored_account.account_name, row.name, &exploits, &read_error))
            << read_error;
        EXPECT_TRUE(exploits.empty());
    }
}

TEST(FixtureStorageOfflineTests, PublishAssignsIntMaxIdEvenOn32BitLong) {
    TempDirGuard root("fixture-f8-intmax");
    const fs::path legacy_dir = root.path() / "players" / "P-T";
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(legacy_dir, error)) << error.message();
    write_text(legacy_dir / "oldhero.10.1.2147483646.1700000000.0", "");

    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.hasher = &hasher;
    FixtureAccountInput input;
    input.email = TEST_EMAIL;
    input.password = TEST_PASSWORD;
    input.characters.push_back({make_sample_record("Finalid", 5), {}});

    const FixturePublicationResult result = publish_fixture_account(input, root.path(), TEST_NOW, options);
    ASSERT_TRUE(result) << result.error()->reason;
    ASSERT_EQ(result.value()->characters.size(), 1u);
    EXPECT_EQ(result.value()->characters[0].idnum, std::numeric_limits<std::int32_t>::max());
}

TEST(FixtureStorageOfflineTests, PublishRefusesPreExistingEmptyAccountDirectory) {
    TempDirGuard root("fixture-f8-empty-dir");
    const fs::path account_dir = root.path() / "accounts" / "P-T" / TEST_EMAIL;
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(account_dir, error)) << error.message();

    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.hasher = &hasher;
    const FixturePublicationResult result =
        publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error()->stage, "claim");
    expect_no_secret_leak(result.error()->reason + result.error()->recovery);
    EXPECT_TRUE(fs::is_directory(account_dir, error));
    EXPECT_TRUE(list_names(account_dir).empty());
}

TEST(FixtureStorageOfflineTests, PublishRollsBackOnLateClaimCollisionAndSecondFileFailure) {
    TempDirGuard root("fixture-f8-faults");
    const fs::path bucket_dir = root.path() / "accounts" / "P-T";
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(bucket_dir, error)) << error.message();
    const fs::path sentinel = bucket_dir / "sentinel.txt";
    write_text(sentinel, "keep intact");
    const fs::path account_dir = bucket_dir / TEST_EMAIL;

    // 1. Late collision immediately before claiming account_dir.
    FaultingOps claim_collision;
    claim_collision.on_create_directory = [&](const fs::path &p, std::error_code &ec) {
        if (p == account_dir) {
            ec = std::make_error_code(std::errc::file_exists);
            return false;
        }
        return PublicationOps::system().create_directory(p, ec);
    };
    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.ops = &claim_collision;
    options.hasher = &hasher;

    const FixturePublicationResult claim_failed =
        publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
    ASSERT_FALSE(claim_failed);
    EXPECT_EQ(claim_failed.error()->stage, "claim");
    EXPECT_TRUE(claim_failed.error()->recovery.empty());
    expect_no_secret_leak(claim_failed.error()->reason);
    EXPECT_EQ(list_names(bucket_dir), std::set<std::string>{"sentinel.txt"});

    // 2. Second-file hard-link failure rolls back first link and claimed directory.
    int link_calls = 0;
    FaultingOps second_link_fail;
    second_link_fail.on_create_hard_link = [&](const fs::path &target, const fs::path &link_path,
                                               std::error_code &ec) {
        ++link_calls;
        if (link_calls == 2) {
            ec = std::make_error_code(std::errc::file_exists);
            return;
        }
        PublicationOps::system().create_hard_link(target, link_path, ec);
    };
    options.ops = &second_link_fail;

    const FixturePublicationResult link_failed =
        publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
    ASSERT_FALSE(link_failed);
    EXPECT_EQ(link_failed.error()->stage, "publish");
    EXPECT_TRUE(link_failed.error()->recovery.empty());
    expect_no_secret_leak(link_failed.error()->reason);
    EXPECT_EQ(list_names(bucket_dir), std::set<std::string>{"sentinel.txt"});
    EXPECT_EQ(read_text(sentinel), "keep intact");
}

TEST(FixtureStorageOfflineTests, PublishRollsBackOnCorruptedReadbackAndUnsupportedLinks) {
    TempDirGuard root("fixture-f8-readback");
    const fs::path bucket_dir = root.path() / "accounts" / "P-T";
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(bucket_dir, error)) << error.message();

    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.hasher = &hasher;
    options.read_file_override = [](const fs::path &path, std::string &out_bytes, std::string &) {
        if (path.filename().string() == "alaric.objects.json") {
            out_bytes = "{corrupt";
            return true;
        }
        std::error_code ec;
        return PublicationOps::system().read_regular_file(path, out_bytes, ec);
    };

    const FixturePublicationResult corrupt =
        publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
    ASSERT_FALSE(corrupt);
    EXPECT_EQ(corrupt.error()->stage, "verify");
    EXPECT_TRUE(corrupt.error()->recovery.empty());
    expect_no_secret_leak(corrupt.error()->reason);
    EXPECT_TRUE(list_names(bucket_dir).empty());

    // Unsupported hard links fail closed with full rollback.
    FaultingOps no_links;
    no_links.on_create_hard_link = [](const fs::path &, const fs::path &, std::error_code &ec) {
        ec = std::make_error_code(std::errc::operation_not_supported);
    };
    FixtureStorageOptions unsupported_options;
    unsupported_options.ops = &no_links;
    unsupported_options.hasher = &hasher;
    const FixturePublicationResult unsupported =
        publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, unsupported_options);
    ASSERT_FALSE(unsupported);
    EXPECT_EQ(unsupported.error()->stage, "publish");
    EXPECT_TRUE(unsupported.error()->recovery.empty());
    EXPECT_TRUE(list_names(bucket_dir).empty());
}

TEST(FixtureStorageOfflineTests, PublishReturnsSuccessAndSafeWarningOnStagingCleanupFailure) {
    TempDirGuard root("fixture-f8-cleanup-warn");
    FaultingOps fail_stage_remove;
    bool failed_once = false;
    fail_stage_remove.on_remove = [&](const fs::path &p, std::error_code &ec) {
        if (!failed_once && p.string().find(".rots-stage-") != std::string::npos) {
            failed_once = true;
            ec = std::make_error_code(std::errc::permission_denied);
            return false;
        }
        return PublicationOps::system().remove(p, ec);
    };

    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.ops = &fail_stage_remove;
    options.hasher = &hasher;

    const FixturePublicationResult result =
        publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
    ASSERT_TRUE(result) << result.error()->reason;
    EXPECT_EQ(result.value()->characters.size(), 2u);
    ASSERT_TRUE(result.value()->cleanup_warning.has_value());
    const std::string &warning = *result.value()->cleanup_warning;
    EXPECT_NE(warning.find(".rots-stage-"), std::string::npos) << warning;
    EXPECT_NE(warning.find("do not retry"), std::string::npos) << warning;
    expect_no_secret_leak(warning);

    // Verified account remains readable on disk.
    account::AccountData stored_account;
    std::string read_error;
    ASSERT_TRUE(account::read_account_file_by_email(root.path().string(), TEST_EMAIL,
                                                    &stored_account, &read_error))
        << read_error;
}

TEST(FixtureStorageOfflineTests, PublishStopsRollbackAndReportsResidueWhenLeafIsReplaced) {
    TempDirGuard root("fixture-f8-replaced-leaf");
    const fs::path account_dir = root.path() / "accounts" / "P-T" / TEST_EMAIL;
    const fs::path replaced_leaf = account_dir / "alaric.character.json";

    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.hasher = &hasher;
    options.read_file_override = [&](const fs::path &path, std::string &out_bytes, std::string &) {
        if (path == replaced_leaf) {
            std::error_code ec;
            fs::remove(replaced_leaf, ec);
            write_text(replaced_leaf, "replaced before rollback");
            out_bytes = "{";
            return true;
        }
        std::error_code ec;
        return PublicationOps::system().read_regular_file(path, out_bytes, ec);
    };

    const FixturePublicationResult result =
        publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error()->stage, "verify");
    EXPECT_FALSE(result.error()->recovery.empty());
    expect_no_secret_leak(result.error()->reason + result.error()->recovery);
    EXPECT_EQ(read_text(replaced_leaf), "replaced before rollback");
}

TEST(FixtureStorageOfflineTests, ReportsAPublishedFileReplacedBeforeItIsReadBack)
{
    const std::pair<const char*, const char*> replaced_files[] = {
        { "account.json", "Published account file no longer matches staging." },
        { "alaric.character.json", "Published character file no longer matches staging." },
        { "alaric.objects.json", "Published objects file no longer matches staging." },
        { "alaric.exploits.json", "Published exploits file no longer matches staging." },
    };
    for (const auto& [file_name, reason] : replaced_files) {
        TempDirGuard root("fixture-replaced");
        // Swaps in a different file with the same bytes, so only its identity gives it away.
        FaultingOps ops;
        ops.on_create_hard_link = [name = file_name](const fs::path& target,
                                      const fs::path& link_path, std::error_code& out_error) {
            PublicationOps::system().create_hard_link(target, link_path, out_error);
            if (link_path.filename() == name) {
                std::error_code error;
                fs::remove(link_path, error);
                fs::copy_file(target, link_path, error);
                EXPECT_FALSE(error) << error.message();
            }
        };
        FakePasswordHasher hasher;
        FixtureStorageOptions options;
        options.ops = &ops;
        options.hasher = &hasher;
        const FixturePublicationResult result = publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
        ASSERT_FALSE(result) << file_name;
        EXPECT_EQ(result.error()->stage, "verify") << file_name;
        EXPECT_EQ(result.error()->reason, reason);
        EXPECT_FALSE(result.error()->recovery.empty()) << file_name;
    }
}

TEST(FixtureStorageOfflineTests, PublishRedactsHashFailure) {
    TempDirGuard root("fixture-f8-hash-fail");
    FakePasswordHasher hasher;
    hasher.fail_hash = true;
    FixtureStorageOptions options;
    options.hasher = &hasher;

    const FixturePublicationResult result =
        publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error()->stage, "hash");
    expect_no_secret_leak(result.error()->reason + result.error()->recovery);
}

TEST(FixtureStorageOfflineTests, RejectsTamperedObjectsCharacterAndAccountBytesOnVerify) {
    const auto run_tamper = [](const std::string &filename, const std::string &replacement) {
        TempDirGuard root("fixture-f8-tamper");
        FakePasswordHasher hasher;
        FixtureStorageOptions options;
        options.hasher = &hasher;
        options.read_file_override = [&](const fs::path &path, std::string &out_bytes,
                                         std::string &) {
            if (path.filename() == filename) {
                out_bytes = replacement;
                return true;
            }
            std::error_code ec;
            return PublicationOps::system().read_regular_file(path, out_bytes, ec);
        };
        const FixturePublicationResult res =
            publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
        ASSERT_FALSE(res) << filename;
        EXPECT_EQ(res.error()->stage, "verify") << filename;
        expect_no_secret_leak(res.error()->reason + res.error()->recovery);
        const fs::path bucket_dir = root.path() / "accounts" / "P-T";
        EXPECT_TRUE(!fs::exists(bucket_dir) || list_names(bucket_dir).empty()) << filename;
    };

    run_tamper("alaric.objects.json", R"({ "version": 1, "items": [ { "vnum": 1 } ] })");
    run_tamper("alaric.character.json",
               R"({ "schema_version": 1, "name": "Alaric", "level": 99 })");
    run_tamper("account.json",
               R"({ "version": 1, "account_name": "player", "password_hash": "x" })");
}

TEST(FixtureStorageOfflineTests, RollbackStopsOnUnexpectedDirectoryEntriesWhenLinksRemoved) {
    TempDirGuard root("fixture-f8-stray-dir");
    const fs::path claimed = root.path() / "claimed";
    PrivateStaging staging;
    ASSERT_TRUE(static_cast<bool>(staging.reserve(root.path(), PublicationOps::system())));
    ASSERT_TRUE(static_cast<bool>(staging.stage_file("entry-1", "hello")));
    ASSERT_TRUE(static_cast<bool>(staging.claim_directory(claimed)));
    ASSERT_TRUE(static_cast<bool>(staging.publish_file("entry-1", claimed / "file.json")));
    // Drop an unexpected file in both claimed dir and staging dir.
    write_text(claimed / "stray.txt", "keep");
    write_text(staging.directory() / "extra.txt", "keep-stage");

    const CleanupReport report = staging.rollback();
    EXPECT_FALSE(report.clean);
    EXPECT_FALSE(report.residue.empty());
    EXPECT_EQ(read_text(claimed / "stray.txt"), "keep");
    EXPECT_EQ(read_text(staging.directory() / "extra.txt"), "keep-stage");
}

TEST(FixtureStorageOfflineTests, HandlesPreCreatedDirsAndPopulatedDecoyLib) {
    // Clean rollback removes accounts/ and accounts/P-T/ created on an empty root.
    {
        TempDirGuard root("fixture-f8-empty-root");
        FaultingOps fail_link;
        fail_link.on_create_hard_link = [](const fs::path &, const fs::path &,
                                           std::error_code &ec) {
            ec = std::make_error_code(std::errc::io_error);
        };
        FakePasswordHasher hasher;
        FixtureStorageOptions options;
        options.ops = &fail_link;
        options.hasher = &hasher;
        const FixturePublicationResult res =
            publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
        ASSERT_FALSE(res);
        EXPECT_TRUE(list_names(root.path()).empty());
    }

    // Pre-existing empty accounts/P-T/ is preserved on failure.
    {
        TempDirGuard root("fixture-f8-preexisting-empty");
        const fs::path bucket_dir = root.path() / "accounts" / "P-T";
        std::error_code ec;
        ASSERT_TRUE(fs::create_directories(bucket_dir, ec)) << ec.message();
        FaultingOps fail_link;
        fail_link.on_create_hard_link = [](const fs::path &, const fs::path &,
                                           std::error_code &ec2) {
            ec2 = std::make_error_code(std::errc::io_error);
        };
        FakePasswordHasher hasher;
        FixtureStorageOptions options;
        options.ops = &fail_link;
        options.hasher = &hasher;
        const FixturePublicationResult res =
            publish_fixture_account(make_sample_input(), root.path(), TEST_NOW, options);
        ASSERT_FALSE(res);
        EXPECT_TRUE(fs::is_directory(bucket_dir, ec));
        EXPECT_TRUE(list_names(bucket_dir).empty());
    }

    // Populated decoy lib/ in cwd must never affect explicit-root scan or ID reservation.
    {
        TempDirGuard base("fixture-f8-decoy");
        const fs::path decoy_lib = base.path() / "decoy_lib";
        const fs::path real_lib = base.path() / "real_lib";
        std::error_code ec;
        ASSERT_TRUE(fs::create_directories(decoy_lib / "players" / "A-E", ec));
        ASSERT_TRUE(fs::create_directories(real_lib, ec));
        write_text(decoy_lib / "players" / "A-E" / "alaric.10.1.9999.1000.0", "decoy");
        CwdGuard cwd(decoy_lib);
        const fs::path before_cwd = fs::current_path(ec);

        FakePasswordHasher hasher;
        FixtureStorageOptions options;
        options.hasher = &hasher;
        const FixturePublicationResult res = publish_fixture_account(make_sample_input(), real_lib, TEST_NOW, options);
        ASSERT_TRUE(res) << res.error()->reason;
        EXPECT_EQ(res.value()->characters[0].idnum, FIRST_FIXTURE_IDNUM);
        EXPECT_EQ(fs::current_path(ec), before_cwd);
        EXPECT_EQ(read_text(decoy_lib / "players" / "A-E" / "alaric.10.1.9999.1000.0"), "decoy");
    }
}

TEST(FixtureStorageOfflineTests, EnforcesReserveIdBoundsAndSaturatesLargePersistentIds) {
    const rots::outcome::Outcome<std::int64_t, FixtureFailure> zero_count = reserve_fixture_id_range(10, 0);
    ASSERT_FALSE(zero_count);
    const rots::outcome::Outcome<std::int64_t, FixtureFailure> negative_high = reserve_fixture_id_range(-1, 2);
    ASSERT_TRUE(negative_high);
    EXPECT_EQ(*negative_high.value(), FIRST_FIXTURE_IDNUM);

    // Character JSON with persistent_id > INT64_MAX must saturate to INT64_MAX (exhausted).
    TempDirGuard root("fixture-f8-u64-id");
    const fs::path acct_dir = root.path() / "accounts" / "A-E" / "big@example.com";
    std::error_code ec;
    ASSERT_TRUE(fs::create_directories(acct_dir, ec));
    write_text(
        acct_dir / "account.json",
        R"({"version":1,"account_name":"big","normalized_email":"big@example.com","email_verified":true,"password_hash":"$6$s$h","password_salt":"s","characters":["Zara"]})");
    dto::CharacterRecord big_char = make_sample_record("Zara", 10);
    big_char.persistent_id = rots::domain_ids::PersistentId{
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 100u};
    const codec::Result<std::string> encoded = rots::persistence_codec::encode_character(big_char);
    ASSERT_TRUE(static_cast<bool>(encoded));
    write_text(acct_dir / "zara.character.json", *encoded.value());
    const rots::outcome::Outcome<FixtureLibInventory, FixtureFailure> inv = scan_fixture_lib(root.path());
    ASSERT_TRUE(inv) << inv.error()->reason;
    EXPECT_EQ(inv.value()->highest_idnum, std::numeric_limits<std::int64_t>::max());
    EXPECT_FALSE(static_cast<bool>(reserve_fixture_id_range(inv.value()->highest_idnum, 1)));
}

TEST(FixtureStorageOfflineTests, RejectsSymlinkDotDotAndMatchesLegacyBucketRules) {
    TempDirGuard root("fixture-f8-sym-dotdot");
    const fs::path real_dir = root.path() / "real";
    const fs::path link_dir = root.path() / "link";
    std::error_code ec;
    ASSERT_TRUE(fs::create_directory(real_dir, ec));
    fs::create_directory_symlink(real_dir, link_dir, ec);
    if (!ec) {
        const rots::outcome::Outcome<fs::path, PublicationError> res = validate_directory_boundary(link_dir / "..", PublicationOps::system());
        EXPECT_FALSE(static_cast<bool>(res));
    }

    // Fail last link (account.json, link #7) and verify full rollback.
    FakePasswordHasher hasher;
    FaultingOps fail_last;
    int link_calls = 0;
    fail_last.on_create_hard_link = [&](const fs::path &src, const fs::path &dst,
                                        std::error_code &link_ec) {
        ++link_calls;
        if (link_calls == 7) {
            link_ec = std::make_error_code(std::errc::permission_denied);
            return;
        }
        PublicationOps::system().create_hard_link(src, dst, link_ec);
    };
    FixtureStorageOptions options;
    options.ops = &fail_last;
    options.hasher = &hasher;
    const FixturePublicationResult failed = publish_fixture_account(make_sample_input(), real_dir, TEST_NOW, options);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error()->stage, "publish");
    EXPECT_TRUE(failed.error()->recovery.empty());
    EXPECT_TRUE(list_names(real_dir).empty());

    // Staging write failure rolls back cleanly without creating account dir.
    FaultingOps fail_write;
    fail_write.on_write_regular_file = [](const fs::path &, std::string_view, fs::perms,
                                          std::error_code &w_ec) {
        w_ec = std::make_error_code(std::errc::no_space_on_device);
        return false;
    };
    options.ops = &fail_write;
    const FixturePublicationResult write_failed =
        publish_fixture_account(make_sample_input(), real_dir, TEST_NOW, options);
    ASSERT_FALSE(write_failed);
    EXPECT_EQ(write_failed.error()->stage, "stage");
    EXPECT_TRUE(write_failed.error()->recovery.empty());
    EXPECT_TRUE(list_names(real_dir).empty());

    // Bucket naming parity check: every published account lands in account_bucket_for_name(email).
    for (const char *email : {
             "alpha@example.com",
             "fiona@example.com",
             "kyle@example.com",
             "piper@example.com",
             "una@example.com",
             "1num@example.com",
         }) {
        SCOPED_TRACE(email);
        TempDirGuard bucket_root("fixture-f8-bucket");
        FixtureStorageOptions bucket_options;
        bucket_options.hasher = &hasher;
        const FixturePublicationResult bucket_res = publish_fixture_account(
            make_sample_input(email), bucket_root.path(), TEST_NOW, bucket_options);
        ASSERT_TRUE(bucket_res) << bucket_res.error()->reason;
        const std::string expected_bucket = account::account_bucket_for_name(email);
        EXPECT_TRUE(fs::is_directory(bucket_root.path() / "accounts" / expected_bucket / email));
    }

    // Default Sha512CryptHasher produces distinct salts/hashes for identical passwords.
    TempDirGuard salt_root("fixture-f8-salts");
    const FixturePublicationResult first_acct = publish_fixture_account(make_sample_input("saltone@example.com"),
                                                    salt_root.path(), TEST_NOW);
    ASSERT_TRUE(first_acct) << first_acct.error()->reason;
    FixtureAccountInput second_input;
    second_input.email = "salttwo@example.com";
    second_input.password = TEST_PASSWORD;
    second_input.characters.push_back({make_sample_record("Cedric", 5), {}});
    const FixturePublicationResult second_acct = publish_fixture_account(second_input, salt_root.path(), TEST_NOW);
    ASSERT_TRUE(second_acct) << second_acct.error()->reason;
    account::AccountData a1;
    account::AccountData a2;
    std::string read_err;
    ASSERT_TRUE(account::read_account_file_by_email(salt_root.path().string(),
                                                    "saltone@example.com", &a1, &read_err))
        << read_err;
    ASSERT_TRUE(account::read_account_file_by_email(salt_root.path().string(),
                                                    "salttwo@example.com", &a2, &read_err))
        << read_err;
    EXPECT_NE(a1.password_salt, a2.password_salt);
    EXPECT_NE(a1.password_hash, a2.password_hash);
    EXPECT_EQ(a1.password_hash.rfind("$6$", 0), 0u);
    EXPECT_EQ(a2.password_hash.rfind("$6$", 0), 0u);
}

TEST(FixtureStorageOfflineTests, ScansLegacyFlatAccountByEmailAndIgnoresWrongCharacterPath) {
    TempDirGuard root("fixture-f8-legacy-flat");
    std::error_code error;
    const fs::path flat_dir = root.path() / "accounts" / "K-O";
    const fs::path email_dir = root.path() / "accounts" / "A-E" / "bob@x.org";
    ASSERT_TRUE(fs::create_directories(flat_dir, error)) << error.message();
    ASSERT_TRUE(fs::create_directories(email_dir, error)) << error.message();

    // Legacy flat record lives in K-O/oldname.json while normalized_email is bob@x.org (bucket
    // A-E). character_links points at a wrong file name that the server ignores.
    dto::AccountRecord existing;
    existing.schema_version = 1;
    existing.account_name = "oldname";
    existing.normalized_email = "bob@x.org";
    existing.password_hash = TEST_HASH;
    existing.password_salt = TEST_SALT;
    existing.characters.push_back("Aragorn");
    existing.character_links.push_back(
        {"Aragorn", "wrong_name.character.json", "aragorn.objects.json", "aragorn.exploits.json"});
    const codec::Result<std::string> encoded_acct = codec::encode_account(existing);
    ASSERT_TRUE(encoded_acct);
    write_text(flat_dir / "oldname.json", *encoded_acct.value());

    dto::CharacterRecord aragorn = make_sample_record("Aragorn", 15);
    aragorn.persistent_id = rots::domain_ids::PersistentId{9000050u};
    const codec::Result<std::string> encoded_char = codec::encode_character(aragorn);
    ASSERT_TRUE(encoded_char);
    write_text(email_dir / "aragorn.character.json", *encoded_char.value());

    // Publishing an unrelated account succeeds and tracks Aragorn's idnum (next ID is 9000051).
    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.hasher = &hasher;
    const FixturePublicationResult published =
        publish_fixture_account(make_sample_input("new@x.org"), root.path(), TEST_NOW, options);
    ASSERT_TRUE(published) << published.error()->stage << ": " << published.error()->reason;
    ASSERT_EQ(published.value()->characters.size(), 2u);
    EXPECT_EQ(published.value()->characters[0].idnum, 9000051);

    // Publishing a character colliding with Aragorn is refused.
    FixtureAccountInput dup_char;
    dup_char.email = "dup@x.org";
    dup_char.password = TEST_PASSWORD;
    dup_char.characters.push_back({make_sample_record("aragorn", 5), {}});
    const FixturePublicationResult refused = publish_fixture_account(dup_char, root.path(), TEST_NOW, options);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error()->stage, "inventory");
    EXPECT_EQ(refused.error()->reason, "Character name is already in the lib.");
}

TEST(FixtureStorageOfflineTests, SkipsEmptyEmailDirectoryMissingAccountJson) {
    TempDirGuard root("fixture-f8-empty-email-dir");
    std::error_code error;
    const fs::path empty_dir = root.path() / "accounts" / "P-T" / "probe@example.com";
    ASSERT_TRUE(fs::create_directories(empty_dir, error)) << error.message();

    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.hasher = &hasher;
    const FixturePublicationResult published = publish_fixture_account(make_sample_input("other@example.com"),
                                                   root.path(), TEST_NOW, options);
    ASSERT_TRUE(published) << published.error()->stage << ": " << published.error()->reason;
    ASSERT_EQ(published.value()->characters.size(), 2u);

    // A symlinked account.json inside an email directory must still fail closed.
    const fs::path target_file = root.path() / "outside.json";
    write_text(target_file, "{}");
    fs::create_symlink(target_file, empty_dir / "account.json", error);
    ASSERT_FALSE(error) << error.message();
    const FixturePublicationResult symlink_failed = publish_fixture_account(make_sample_input("third@example.com"),
                                                        root.path(), TEST_NOW, options);
    ASSERT_FALSE(symlink_failed);
    EXPECT_EQ(symlink_failed.error()->stage, "inventory");
}

TEST(FixtureStorageOfflineTests, AllowsEmailLessFlatAccountWithoutCharactersAndRecordsAccountName) {
    FakePasswordHasher hasher;
    FixtureStorageOptions options;
    options.hasher = &hasher;

    // 1. An email-less, character-less legacy flat record is accepted, and its account name is
    //    recorded so allocation avoids colliding with it.
    TempDirGuard root("fixture-f8-emailless-empty");
    std::error_code error;
    const fs::path flat_dir = root.path() / "accounts" / "K-O";
    ASSERT_TRUE(fs::create_directories(flat_dir, error)) << error.message();

    dto::AccountRecord empty_legacy;
    empty_legacy.schema_version = 1;
    empty_legacy.account_name = "legacy";
    empty_legacy.normalized_email = "";
    empty_legacy.password_hash = TEST_HASH;
    empty_legacy.password_salt = TEST_SALT;
    const codec::Result<std::string> encoded_empty = codec::encode_account(empty_legacy);
    ASSERT_TRUE(encoded_empty);
    write_text(flat_dir / "legacy.json", *encoded_empty.value());

    const rots::outcome::Outcome<FixtureLibInventory, FixtureFailure> inventory = scan_fixture_lib(root.path());
    ASSERT_TRUE(inventory) << inventory.error()->stage << ": " << inventory.error()->reason;
    EXPECT_EQ(inventory.value()->account_names_lower.count("legacy"), 1u);
    EXPECT_TRUE(inventory.value()->emails_lower.empty());

    const FixturePublicationResult published = publish_fixture_account(make_sample_input("legacy@x.org"),
                                                   root.path(), TEST_NOW, options);
    ASSERT_TRUE(published) << published.error()->stage << ": " << published.error()->reason;
    account::AccountData written_account;
    std::string read_error;
    ASSERT_TRUE(account::read_account_file_by_email(root.path().string(), "legacy@x.org",
                                                    &written_account, &read_error))
        << read_error;
    EXPECT_NE(written_account.account_name, "legacy");

    // 2. An email-less flat record that lists characters must fail cleanly (no directory to look
    //    them up in).
    TempDirGuard with_char_root("fixture-f8-emailless-chars");
    const fs::path with_char_dir = with_char_root.path() / "accounts" / "K-O";
    ASSERT_TRUE(fs::create_directories(with_char_dir, error)) << error.message();

    dto::AccountRecord with_chars = empty_legacy;
    with_chars.characters.push_back("Aragorn");
    const codec::Result<std::string> encoded_with_chars = codec::encode_account(with_chars);
    ASSERT_TRUE(encoded_with_chars);
    write_text(with_char_dir / "legacy.json", *encoded_with_chars.value());

    const FixturePublicationResult refused_chars = publish_fixture_account(make_sample_input("new@x.org"),
                                                       with_char_root.path(), TEST_NOW, options);
    ASSERT_FALSE(refused_chars);
    EXPECT_EQ(refused_chars.error()->stage, "inventory");
    EXPECT_EQ(refused_chars.error()->reason, "An account record has an invalid email.");

    // 3. A non-empty unsafe email on disk must still fail closed even when no characters are
    //    listed (rejected by decode_account before directory resolution).
    TempDirGuard unsafe_email_root("fixture-f8-unsafe-email");
    const fs::path unsafe_dir = unsafe_email_root.path() / "accounts" / "K-O";
    ASSERT_TRUE(fs::create_directories(unsafe_dir, error)) << error.message();

    write_text(unsafe_dir / "legacy.json",
               std::string("{\"version\":1,\"account_name\":\"legacy\",\"normalized_email\":"
                           "\"../escape\",\"password_hash\":\"") +
                   std::string(TEST_HASH) + "\",\"password_salt\":\"" + std::string(TEST_SALT) +
                   "\"}");

    const FixturePublicationResult refused_unsafe = publish_fixture_account(make_sample_input("new@x.org"),
                                                        unsafe_email_root.path(), TEST_NOW,
                                                        options);
    ASSERT_FALSE(refused_unsafe);
    EXPECT_EQ(refused_unsafe.error()->stage, "inventory");
    EXPECT_EQ(refused_unsafe.error()->reason, "An account record is malformed or invalid.");
}
