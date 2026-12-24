#include "path_boundary.h"
#include "rotstool_command.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace rotstool::paths {
namespace {

namespace disk = std::filesystem;
using BoundaryResult = rots::outcome::Outcome<disk::path, BoundaryError>;

// Portable temporary directory guard using standard C++ filesystem only.
class BoundaryTempDir final {
public:
    // Creates a uniquely named owner-only temp directory; records a gtest failure and leaves
    // path() empty if all attempts fail.
    explicit BoundaryTempDir(std::string_view label)
    {
        std::error_code error;
        const disk::path base = disk::temp_directory_path(error);
        EXPECT_FALSE(error) << error.message();
        for (int attempt = 0; attempt < 64; ++attempt) {
            const std::string id_text = std::to_string(next_id_++);
            const std::string attempt_text = std::to_string(attempt);
            const std::string folder_name = std::string(label) + "-" + id_text + "-" + attempt_text;
            const disk::path candidate = base / folder_name;
            error.clear();
            if (disk::create_directory(candidate, error) && !error) {
                error.clear();
                disk::permissions(
                    candidate, disk::perms::owner_all, disk::perm_options::replace, error);
                EXPECT_FALSE(error) << error.message();
                path_ = candidate;
                return;
            }
        }
        ADD_FAILURE() << "Could not create temporary directory for " << label;
    }

    BoundaryTempDir(const BoundaryTempDir&) = delete;
    BoundaryTempDir& operator=(const BoundaryTempDir&) = delete;
    BoundaryTempDir(BoundaryTempDir&&) = delete;
    BoundaryTempDir& operator=(BoundaryTempDir&&) = delete;

    ~BoundaryTempDir()
    {
        if (!path_.empty()) {
            std::error_code error;
            disk::remove_all(path_, error);
            EXPECT_FALSE(error) << "Failed to remove temporary directory " << path_.string()
                                << ": " << error.message();
        }
    }

    // Returns the owned directory path, or empty if creation failed.
    [[nodiscard]] const disk::path& path() const noexcept
    {
        return path_;
    }

private:
    static inline int next_id_ = 0; // Per-process unique counter for temp directory names.
    disk::path path_; // Owned temporary directory deleted on destruction.
};

// Temporarily switches the process working directory and restores it on scope exit.
class WorkingDirectoryGuard final {
public:
    // Switches to target_dir after saving the current directory; records a gtest failure on error.
    explicit WorkingDirectoryGuard(const disk::path& target_dir)
    {
        std::error_code error;
        original_ = disk::current_path(error);
        EXPECT_FALSE(error) << error.message();
        if (error) {
            original_.clear();
            return;
        }
        disk::current_path(target_dir, error);
        EXPECT_FALSE(error) << error.message();
        if (error) {
            original_.clear();
        }
    }

    WorkingDirectoryGuard(const WorkingDirectoryGuard&) = delete;
    WorkingDirectoryGuard& operator=(const WorkingDirectoryGuard&) = delete;
    WorkingDirectoryGuard(WorkingDirectoryGuard&&) = delete;
    WorkingDirectoryGuard& operator=(WorkingDirectoryGuard&&) = delete;

    ~WorkingDirectoryGuard()
    {
        if (!original_.empty()) {
            std::error_code error;
            disk::current_path(original_, error);
            EXPECT_FALSE(error) << "Failed to restore working directory " << original_.string()
                                << ": " << error.message();
        }
    }

    // Returns true when the working directory switch succeeded and will be restored.
    [[nodiscard]] bool active() const noexcept
    {
        return !original_.empty();
    }

private:
    disk::path original_; // Saved working directory restored on destruction.
};

// Creates missing parent directories and writes bytes to file, aborting the test on I/O failure.
void write_bytes(const disk::path& file, std::string_view bytes)
{
    std::error_code error;
    const disk::path parent = file.parent_path();
    disk::create_directories(parent, error);
    ASSERT_FALSE(error) << error.message();
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(output.is_open()) << file.string();
    const char* byte_data = bytes.data();
    const auto byte_count = static_cast<std::streamsize>(bytes.size());
    output.write(byte_data, byte_count);
    output.close();
    ASSERT_TRUE(output.good()) << file.string();
}

TEST(PathBoundaryTests, RejectsEmptyNulRelativeAndDotDot)
{
    EXPECT_FALSE(resolve_boundary_path(""));

    const std::string with_nul("abc\0def", 7);
    const disk::path nul_path(with_nul);
    EXPECT_FALSE(resolve_boundary_path(nul_path));

    const BoundaryOptions require_absolute {
        RelativePathPolicy::REQUIRE_ABSOLUTE,
        LeafExistencePolicy::MAY_BE_ABSENT,
    };
    EXPECT_FALSE(resolve_boundary_path("relative/path", require_absolute));

    BoundaryTempDir temp("rotstool-boundary-dotdot");
    const disk::path real_dir = temp.path() / "real";
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(real_dir, error)) << error.message();
    EXPECT_FALSE(resolve_boundary_path(real_dir / ".." / "real"));

#ifndef _WIN32
    const disk::path link_dir = temp.path() / "link";
    disk::create_directory_symlink(real_dir, link_dir, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(resolve_boundary_path(link_dir / ".."));
    EXPECT_FALSE(resolve_boundary_path(link_dir / ".." / "real"));
#endif
}

TEST(PathBoundaryTests, ResolvesSymlinkedAncestorsAndRejectsBoundarySymlink)
{
    BoundaryTempDir temp("rotstool-boundary-links");
    const disk::path real_parent = temp.path() / "real-parent";
    const disk::path real_child = real_parent / "child";
    std::error_code error;
    ASSERT_TRUE(disk::create_directories(real_child, error)) << error.message();

    const disk::path expected_canonical = disk::weakly_canonical(real_child, error);
    ASSERT_FALSE(error) << error.message();

#ifndef _WIN32
    const disk::path ancestor_link = temp.path() / "ancestor-link";
    disk::create_directory_symlink(real_parent, ancestor_link, error);
    ASSERT_FALSE(error) << error.message();

    const BoundaryResult via_ancestor = resolve_boundary_path(ancestor_link / "child");
    ASSERT_TRUE(via_ancestor) << via_ancestor.error()->reason;
    EXPECT_EQ(*via_ancestor.value(), expected_canonical);

    const disk::path ancestor_child = ancestor_link / "child";
    const std::string ancestor_child_slash = ancestor_child.string() + "/";
    const BoundaryResult via_trailing_slash = resolve_boundary_path(ancestor_child_slash);
    ASSERT_TRUE(via_trailing_slash) << via_trailing_slash.error()->reason;
    EXPECT_EQ(*via_trailing_slash.value(), expected_canonical);

    // A symlink at the boundary leaf itself must be rejected even with a trailing slash.
    EXPECT_FALSE(resolve_boundary_path(ancestor_link));
    const std::string ancestor_link_slash = ancestor_link.string() + "/";
    EXPECT_FALSE(resolve_boundary_path(ancestor_link_slash));

    // A dangling symlink at the boundary leaf must be rejected even when absence is allowed.
    const disk::path dangling = temp.path() / "dangling";
    const disk::path nonexistent_target = temp.path() / "nonexistent";
    disk::create_symlink(nonexistent_target, dangling, error);
    ASSERT_FALSE(error) << error.message();
    const BoundaryOptions allow_absent {
        RelativePathPolicy::REQUIRE_ABSOLUTE,
        LeafExistencePolicy::MAY_BE_ABSENT,
    };
    EXPECT_FALSE(resolve_boundary_path(dangling, allow_absent));

    // A missing leaf beneath a symlinked ancestor resolves cleanly when absence is allowed.
    const BoundaryResult missing_child = resolve_boundary_path(ancestor_link / "future-child", allow_absent);
    ASSERT_TRUE(missing_child) << missing_child.error()->reason;
    const disk::path& missing_child_path = *missing_child.value();
    const disk::path expected_missing = expected_canonical.parent_path() / "future-child";
    EXPECT_EQ(missing_child_path, expected_missing);
    EXPECT_FALSE(resolve_boundary_path(ancestor_link / "future-child"));
#endif
}

TEST(PathBoundaryTests, OperationalImportAcceptsSymlinkedAncestorAndRejectsWrongBoardCase)
{
    BoundaryTempDir temp("rotstool-op-boundary");
    const disk::path real_base = temp.path() / "real";
    const disk::path source = real_base / "source";
    const disk::path destination = real_base / "destination";
    std::error_code error;
    ASSERT_TRUE(disk::create_directories(source / "boards", error)) << error.message();
    ASSERT_TRUE(disk::create_directories(source / "misc", error)) << error.message();
    ASSERT_TRUE(disk::create_directory(destination, error)) << error.message();
    disk::permissions(destination, disk::perms::owner_all, disk::perm_options::replace, error);
    ASSERT_FALSE(error) << error.message();
    write_bytes(source / "misc/plrmail", "");
    write_bytes(source / "misc/pklist", "");
    write_bytes(source / "misc/badsites", "");

#ifndef _WIN32
    const disk::path alias_base = temp.path() / "alias";
    disk::create_directory_symlink(real_base, alias_base, error);
    ASSERT_FALSE(error) << error.message();

    std::ostringstream out;
    std::ostringstream err;
    const std::string source_arg = (alias_base / "source").string();
    const std::string destination_arg = (alias_base / "destination").string();
    const int exit_code = run_rotstool({
        "operational",
        "import",
        "--producer",
        "jammy-i386",
        "--source",
        source_arg,
        "--destination",
        destination_arg,
    }, out, err);
    EXPECT_EQ(exit_code, EXIT_CODE_SUCCESS) << err.str();

    // Symlink at the root boundary itself is still rejected.
    const disk::path source_link = temp.path() / "source-link";
    const disk::path second_destination = real_base / "destination-2";
    ASSERT_TRUE(disk::create_directory(second_destination, error)) << error.message();
    disk::permissions(
        second_destination, disk::perms::owner_all, disk::perm_options::replace, error);
    ASSERT_FALSE(error) << error.message();
    disk::create_directory_symlink(source, source_link, error);
    ASSERT_FALSE(error) << error.message();

    out.str("");
    err.str("");
    const std::string source_link_arg = source_link.string();
    const std::string second_destination_arg = second_destination.string();
    const int symlink_exit = run_rotstool({
        "operational",
        "import",
        "--producer",
        "jammy-i386",
        "--source",
        source_link_arg,
        "--destination",
        second_destination_arg,
    }, out, err);
    EXPECT_EQ(symlink_exit, EXIT_CODE_FAILURE);
    const std::string err_text = err.str();
    EXPECT_NE(err_text.find("INVALID_ROOT_PATH"), std::string::npos) << err_text;
#endif

    // Lowercase "alkar.boa" must fail even on case-insensitive filesystems like APFS.
    const disk::path case_destination = real_base / "destination-case";
    ASSERT_TRUE(disk::create_directory(case_destination, error)) << error.message();
    disk::permissions(
        case_destination, disk::perms::owner_all, disk::perm_options::replace, error);
    ASSERT_FALSE(error) << error.message();
    write_bytes(source / "boards/alkar.boa", "");

    std::ostringstream case_out;
    std::ostringstream case_err;
    const std::string source_case_arg = source.string();
    const std::string case_destination_arg = case_destination.string();
    const int case_exit = run_rotstool({
        "operational",
        "import",
        "--producer",
        "jammy-i386",
        "--source",
        source_case_arg,
        "--destination",
        case_destination_arg,
    }, case_out, case_err);
    EXPECT_EQ(case_exit, EXIT_CODE_FAILURE);
    const std::string case_err_text = case_err.str();
    EXPECT_NE(case_err_text.find("file=boards/alkar.boa reason=BOARD_NAME_CASE_MISMATCH"), std::string::npos) << case_err_text;
}

TEST(PathBoundaryTests, HandlesRootChainsLoopsAndMissingIntermediates)
{
    BoundaryTempDir temp("rotstool-boundary-edges");
    std::error_code error;
    const disk::path temp_path = temp.path();
    const disk::path root_path = temp_path.root_path();
    const BoundaryResult resolved_root = resolve_boundary_path(root_path);
    ASSERT_TRUE(resolved_root) << resolved_root.error()->reason;
    EXPECT_EQ(*resolved_root.value(), root_path);

    const disk::path real_parent = temp_path / "real-edge";
    const disk::path real_child = real_parent / "child";
    ASSERT_TRUE(disk::create_directories(real_child, error)) << error.message();
    const disk::path expected_child = disk::weakly_canonical(real_child, error);
    ASSERT_FALSE(error) << error.message();

    const BoundaryOptions allow_absent {
        RelativePathPolicy::REQUIRE_ABSOLUTE,
        LeafExistencePolicy::MAY_BE_ABSENT,
    };
    const disk::path missing_nested_path = real_parent / "missing-a" / "missing-b";
    const BoundaryResult nested_missing = resolve_boundary_path(missing_nested_path, allow_absent);
    ASSERT_TRUE(nested_missing) << nested_missing.error()->reason;
    const disk::path& nested_missing_path = *nested_missing.value();
    const disk::path expected_nested = expected_child.parent_path() / "missing-a" / "missing-b";
    EXPECT_EQ(nested_missing_path, expected_nested);

    // Repeated trailing slashes normalize cleanly.
    const std::string real_child_slashes = real_child.string() + "///";
    const BoundaryResult repeated_slashes = resolve_boundary_path(real_child_slashes);
    ASSERT_TRUE(repeated_slashes) << repeated_slashes.error()->reason;
    EXPECT_EQ(*repeated_slashes.value(), expected_child);

    // A regular file as an intermediate component fails inspection even when absence is allowed.
    const disk::path regular_file = temp_path / "not-a-dir";
    write_bytes(regular_file, "x");
    EXPECT_FALSE(resolve_boundary_path(regular_file / "child", allow_absent));

#ifndef _WIN32
    // Multi-hop symlink chain as ancestor resolves, while chain as boundary leaf is rejected.
    const disk::path link1 = temp_path / "link1";
    const disk::path link2 = temp_path / "link2";
    disk::create_directory_symlink(real_parent, link2, error);
    ASSERT_FALSE(error) << error.message();
    disk::create_directory_symlink(link2, link1, error);
    ASSERT_FALSE(error) << error.message();

    const BoundaryResult via_chain = resolve_boundary_path(link1 / "child");
    ASSERT_TRUE(via_chain) << via_chain.error()->reason;
    EXPECT_EQ(*via_chain.value(), expected_child);
    EXPECT_FALSE(resolve_boundary_path(link1));
    const std::string link1_slashes = link1.string() + "///";
    EXPECT_FALSE(resolve_boundary_path(link1_slashes));
    EXPECT_FALSE(resolve_boundary_path(link1 / "."));

    // Symlink loop is rejected under both existence policies.
    const disk::path loop_a = temp_path / "loop-a";
    const disk::path loop_b = temp_path / "loop-b";
    disk::create_directory_symlink(loop_b, loop_a, error);
    ASSERT_FALSE(error) << error.message();
    disk::create_directory_symlink(loop_a, loop_b, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(resolve_boundary_path(loop_a));
    EXPECT_FALSE(resolve_boundary_path(loop_a, allow_absent));
    EXPECT_FALSE(resolve_boundary_path(loop_a / "child", allow_absent));

    // Symlink to "/" is rejected as a boundary leaf.
    const disk::path link_to_root = temp_path / "link-root";
    disk::create_directory_symlink(root_path, link_to_root, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(resolve_boundary_path(link_to_root));

    // Dangling symlink as an ancestor of a missing leaf must be rejected.
    const disk::path dangling = temp_path / "dangling-parent";
    const disk::path missing_parent_target = temp_path / "does-not-exist";
    disk::create_directory_symlink(missing_parent_target, dangling, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(resolve_boundary_path(dangling / "child", allow_absent));

    // ALLOW_RELATIVE resolves cleanly when cwd sits beneath a symlinked ancestor.
    {
        const WorkingDirectoryGuard cwd_guard(link1);
        ASSERT_TRUE(cwd_guard.active());
        const BoundaryResult relative_child = resolve_boundary_path("child");
        ASSERT_TRUE(relative_child) << relative_child.error()->reason;
        EXPECT_EQ(*relative_child.value(), expected_child);
    }
#endif
}

TEST(PathBoundaryTests, RejectsCaseInsensitiveCollisionsAcrossCommandsWhenVolumeFoldsCase)
{
    BoundaryTempDir temp("rotstool-apfs-case");
    const disk::path temp_path = temp.path();
    const disk::path lower = temp_path / "world";
    const disk::path upper = temp_path / "World";
    std::error_code error;
    ASSERT_TRUE(disk::create_directories(lower, error)) << error.message();
    const bool case_insensitive = disk::exists(upper, error) && !error;

    // Fixture spec case-insensitive character collision is rejected on every filesystem.
    const disk::path fixtures_lib = temp_path / "fix-lib";
    ASSERT_TRUE(disk::create_directory(fixtures_lib, error)) << error.message();
    disk::permissions(fixtures_lib, disk::perms::owner_all, disk::perm_options::replace, error);
    ASSERT_FALSE(error) << error.message();
    const disk::path duplicate_spec = temp_path / "dup-spec.json";
    write_bytes(duplicate_spec,
        R"({"account":{"email":"case@example.com","password":"CasePassword1"},"characters":[{"name":"Zelora","race":"human","sex":"female","class":"wizard","level":1,"load_room":1101},{"name":"zElora","race":"human","sex":"male","class":"warrior","level":1,"load_room":1101}]})");
    std::ostringstream fixtures_out;
    std::ostringstream fixtures_err;
    const std::string fixtures_lib_arg = fixtures_lib.string();
    const std::string duplicate_spec_arg = duplicate_spec.string();
    const int fixtures_exit = run_rotstool({
        "fixtures",
        "write",
        "--lib",
        fixtures_lib_arg,
        "--random-seed=1",
        duplicate_spec_arg,
    }, fixtures_out, fixtures_err);
    EXPECT_EQ(fixtures_exit, EXIT_CODE_FAILURE);
    const std::string fixtures_err_text = fixtures_err.str();
    EXPECT_NE(fixtures_err_text.find("zElora"), std::string::npos) << fixtures_err_text;

    if (!case_insensitive) {
        GTEST_SKIP() << "Filesystem is case-sensitive.";
    }

    // operational import: case-aliased --source and --destination must be rejected as overlapping.
    const disk::path source_dir_input = temp_path / "opsrc";
    ASSERT_TRUE(disk::create_directories(source_dir_input / "boards", error)) << error.message();
    ASSERT_TRUE(disk::create_directories(source_dir_input / "misc", error)) << error.message();
    disk::permissions(
        source_dir_input, disk::perms::owner_all, disk::perm_options::replace, error);
    ASSERT_FALSE(error) << error.message();
    write_bytes(source_dir_input / "misc/plrmail", "");
    write_bytes(source_dir_input / "misc/pklist", "");
    write_bytes(source_dir_input / "misc/badsites", "");

    std::ostringstream operational_out;
    std::ostringstream operational_err;
    const std::string source_input_arg = source_dir_input.string();
    const disk::path upper_source = temp_path / "OPSRC";
    const std::string upper_source_arg = upper_source.string();
    const int operational_exit = run_rotstool({
        "operational",
        "import",
        "--producer",
        "jammy-i386",
        "--source",
        source_input_arg,
        "--destination",
        upper_source_arg,
    }, operational_out, operational_err);
    EXPECT_EQ(operational_exit, EXIT_CODE_FAILURE);

    // catalog objects: --output inside case-aliased --lib is rejected as OUTPUT_INSIDE_SOURCE.
    disk::path fixture_world("tests/fixtures/persistence/world");
    const bool fixture_exists = disk::exists(fixture_world, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        EXPECT_FALSE(error) << fixture_world.string() << ": " << error.message();
    }

    if (!fixture_exists || error) {
        error.clear();
        const disk::path current_file(__FILE__);
        const disk::path tests_dir = current_file.parent_path();
        const disk::path source_dir = tests_dir.parent_path();
        const disk::path repo_root = source_dir.parent_path();
        fixture_world = repo_root / "tests/fixtures/persistence/world";
    }
    disk::copy(fixture_world, lower / "world", disk::copy_options::recursive, error);
    ASSERT_FALSE(error) << error.message();
    const disk::path inside_out = lower / "inside";
    ASSERT_TRUE(disk::create_directory(inside_out, error)) << error.message();
    disk::permissions(inside_out, disk::perms::owner_all, disk::perm_options::replace, error);
    ASSERT_FALSE(error) << error.message();

    std::ostringstream catalog_out;
    std::ostringstream catalog_err;
    const std::string upper_arg = upper.string();
    const disk::path inside_output = inside_out / "objects.html";
    const std::string inside_output_arg = inside_output.string();
    const int inside_exit = run_rotstool({
        "catalog",
        "objects",
        "--lib",
        upper_arg,
        "--output",
        inside_output_arg,
        "all",
    }, catalog_out, catalog_err);
    EXPECT_EQ(inside_exit, EXIT_CODE_FAILURE);
    const std::string inside_err_text = catalog_err.str();
    EXPECT_NE(inside_err_text.find("OUTPUT_INSIDE_SOURCE"), std::string::npos) << inside_err_text;

    // catalog objects: pre-existing OBJECTS.HTML blocks --output .../objects.html on APFS.
    const disk::path out_dir = temp_path / "cat-out";
    ASSERT_TRUE(disk::create_directory(out_dir, error)) << error.message();
    disk::permissions(out_dir, disk::perms::owner_all, disk::perm_options::replace, error);
    ASSERT_FALSE(error) << error.message();
    write_bytes(out_dir / "OBJECTS.HTML", "existing");

    catalog_out.str("");
    catalog_err.str("");
    const std::string lower_arg = lower.string();
    const disk::path existing_output = out_dir / "objects.html";
    const std::string existing_output_arg = existing_output.string();
    const int exists_exit = run_rotstool({
        "catalog",
        "objects",
        "--lib",
        lower_arg,
        "--output",
        existing_output_arg,
        "all",
    }, catalog_out, catalog_err);
    EXPECT_EQ(exists_exit, EXIT_CODE_FAILURE);
    const std::string exists_err_text = catalog_err.str();
    EXPECT_NE(exists_err_text.find("OUTPUT_ALREADY_EXISTS"), std::string::npos) << exists_err_text;
}

} // namespace
} // namespace rotstool::paths
