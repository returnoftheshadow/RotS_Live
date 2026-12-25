#include "../storage_fs/tests/storage_fixture.h"
#include "catalog_objects_command.h"
#include "fixtures/obj2html/catalog_html.h"
#include "import_roots.h"
#include "private_publication.h"
#include "rotstool_command.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace rotstool {
namespace {

    namespace disk = std::filesystem;

    disk::path repo_world_fixture()
    {
        return disk::path(__FILE__).parent_path().parent_path().parent_path()
            / "tests/fixtures/persistence/world";
    }

    bool has_staging_residue(const disk::path& dir)
    {
        std::error_code error;
        for (const disk::directory_entry& entry : disk::directory_iterator(dir, error)) {
            if (entry.path().filename().string().rfind(".rots-catalog-", 0) == 0) {
                return true;
            }
        }
        return false;
    }

    std::map<std::string, std::string> snapshot_tree(const disk::path& root)
    {
        std::map<std::string, std::string> snap;
        std::error_code error;
        for (const disk::directory_entry& entry : disk::recursive_directory_iterator(root, error)) {
            if (!entry.is_regular_file(error)) {
                continue;
            }
            std::ifstream input(entry.path(), std::ios::binary);
            snap[disk::relative(entry.path(), root, error).generic_string()] = {
                std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()
            };
        }
        return snap;
    }

    void write_file_bytes(const disk::path& path, const std::string& content)
    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(stream.is_open()) << path;
        stream.write(content.data(), static_cast<std::streamsize>(content.size()));
        stream.close();
        ASSERT_FALSE(stream.fail()) << path;
    }

    // Failures and races a test can inject into one catalog export. Empty members inject nothing.
    struct CatalogFaults {
        std::function<void(const disk::path& output)> before_link; // Just before publishing.
        std::function<void(const disk::path& output)> after_link; // Published, not yet verified.
        std::errc link_error { }; // Reported by the hard link when set.
        bool readback_fails = false; // The published file does not read back as rendered.
        bool staging_removal_fails = false; // No staged file or staging folder can be removed.
        bool output_removal_fails = false; // The published file cannot be rolled back.
    };

    // Injects one CatalogFaults into the publisher's file operations.
    class FaultingOps final : public publication::PublicationOps {
    public:
        explicit FaultingOps(const CatalogFaults& faults)
            : faults(faults)
        {
        }

        void create_hard_link(const disk::path& target, const disk::path& link_path,
            std::error_code& out_error) const noexcept override
        {
            if (faults.before_link) {
                faults.before_link(link_path);
            }
            if (faults.link_error != std::errc { }) {
                out_error = std::make_error_code(faults.link_error);
                return;
            }
            PublicationOps::create_hard_link(target, link_path, out_error);
            if (!out_error && faults.after_link) {
                faults.after_link(link_path);
            }
        }

        bool read_regular_file(const disk::path& path, std::string& out_bytes,
            std::error_code& out_error) const noexcept override
        {
            if (faults.readback_fails) {
                out_error = std::make_error_code(std::errc::io_error);
                return false;
            }
            return PublicationOps::read_regular_file(path, out_bytes, out_error);
        }

        bool remove(const disk::path& path, std::error_code& out_error) const noexcept override
        {
            const bool is_staging = path.string().find(".rots-catalog-") != std::string::npos;
            if (is_staging ? faults.staging_removal_fails : faults.output_removal_fails) {
                out_error = std::make_error_code(std::errc::permission_denied);
                return false;
            }
            return PublicationOps::remove(path, out_error);
        }

    private:
        const CatalogFaults& faults; // What to inject; outlives this object.
    };

    int run_with_faults(const std::vector<std::string>& arguments, std::ostream& out,
        std::ostream& err, const CatalogFaults& faults)
    {
        return run_catalog_objects_with_ops(arguments, out, err, FaultingOps(faults));
    }

    // Replaces the random part of a staging folder name so whole messages can be compared.
    std::string with_staging_name_masked(std::string text)
    {
        const std::string prefix = ".rots-catalog-";
        constexpr std::size_t RANDOM_DIGITS = 16;
        std::size_t at = text.find(prefix);
        while (at != std::string::npos) {
            const std::size_t digits = at + prefix.size();
            const std::size_t end = text.find_first_not_of("0123456789abcdef", digits);
            EXPECT_EQ(end - digits, RANDOM_DIGITS) << text;
            text.replace(digits, end - digits, "*");
            at = text.find(prefix, digits);
        }
        return text;
    }

    class CatalogObjectsTest : public rots::storage_fs::testing_support::ScratchTree {
    protected:
        void SetUp() override
        {
            ASSERT_NO_FATAL_FAILURE(ScratchTree::SetUp());
            std::error_code error;
            disk::create_directories(root / "lib/world", error);
            ASSERT_FALSE(error) << error.message();
            disk::copy(repo_world_fixture(), root / "lib/world",
                disk::copy_options::recursive, error);
            ASSERT_FALSE(error) << error.message();
            ASSERT_TRUE(disk::create_directory(root / "output", error)) << error.message();
            disk::permissions(root / "output", disk::perms::owner_all, error);
            ASSERT_FALSE(error) << error.message();
        }

        std::vector<std::string> base_args(const std::string& selector) const
        {
            return { "catalog", "objects",
                "--lib", (root / "lib").string(),
                "--output", (root / "output/objects.html").string(),
                selector };
        }

        // The arguments after the command's own name, for a file in the output folder.
        std::vector<std::string> args_for(const std::string& file_name) const
        {
            return { "--lib", (root / "lib").string(), "--output",
                (root / "output" / file_name).string(), "all" };
        }
    };

    TEST(CatalogObjectsHelp, PrintsUsageThroughRotstoolHelp)
    {
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_rotstool({ "help", "catalog", "objects" }, out, err), EXIT_CODE_SUCCESS);
        EXPECT_NE(out.str().find("catalog objects --lib <offline-lib> --output <new-file>"),
            std::string::npos);
        EXPECT_TRUE(err.str().empty());
    }

    TEST_F(CatalogObjectsTest, ExportsPrivateVerifiedCatalogFromSyntheticWorld)
    {
        std::ostringstream out;
        std::ostringstream err;
        const int code = run_rotstool(base_args("all"), out, err);
        ASSERT_EQ(code, EXIT_CODE_SUCCESS) << err.str();
        EXPECT_TRUE(err.str().empty());
        EXPECT_NE(out.str().find("tables=1 entries=1 problems=0 matches=0"), std::string::npos);
        EXPECT_FALSE(has_staging_residue(root / "output"));

        const std::string html = bytes("output/objects.html");
        EXPECT_NE(html.find("<H2> Keys </H2>"), std::string::npos);
        EXPECT_NE(html.find("a brass key"), std::string::npos);
        EXPECT_NE(html.find("</HTML>\n"), std::string::npos);

#ifndef _WIN32
        std::error_code error;
        const disk::file_status status = disk::symlink_status(root / "output/objects.html", error);
        ASSERT_FALSE(error);
        constexpr disk::perms exposed = disk::perms::group_all | disk::perms::others_all;
        EXPECT_EQ(status.permissions() & exposed, disk::perms::none);
#endif
    }

    TEST_F(CatalogObjectsTest, RejectsUsageErrorsWithoutTouchingDisk)
    {
        const std::vector<std::vector<std::string>> bad_invocations {
            { "catalog", "objects" },
            { "catalog", "objects", "--lib", (root / "lib").string() },
            { "catalog", "objects", "--output", (root / "output/objects.html").string(), "all" },
            { "catalog", "objects", "--lib", (root / "lib").string(),
                "--lib", (root / "lib").string(),
                "--output", (root / "output/objects.html").string(), "all" },
            { "catalog", "objects", "--lib", (root / "lib").string(),
                "--output", (root / "output/objects.html").string(),
                "--unknown", "all" },
            { "catalog", "objects", "--lib", (root / "lib").string(),
                "--output", (root / "output/objects.html").string(), "bogus" },
        };
        for (const std::vector<std::string>& args : bad_invocations) {
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool(args, out, err), EXIT_CODE_USAGE);
            EXPECT_TRUE(out.str().empty());
            EXPECT_NE(err.str().find("usage: rotstool catalog objects"), std::string::npos);
        }
        EXPECT_TRUE(disk::is_empty(root / "output"));
    }

    TEST_F(CatalogObjectsTest, RefusesMalformedWorldWithoutLeakingPathOrText)
    {
        write_file_bytes(root / "lib/world/obj/index", "PRIVATE_FILE.obj\n$\n");
        write_file_bytes(root / "lib/world/obj/PRIVATE_FILE.obj",
            "#1106\nPRIVATE_KEY_TEXT~\nPRIVATE_WORLD_DESC~\n~\n~\nbad_type\n");
        const std::map<std::string, std::string> before = snapshot_tree(root / "lib");

        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_rotstool(base_args("all"), out, err), EXIT_CODE_FAILURE);
        EXPECT_TRUE(out.str().empty());
        EXPECT_NE(err.str().find("WORLD_LOAD_FAILED"), std::string::npos);
        EXPECT_EQ(err.str().find("PRIVATE_KEY_TEXT"), std::string::npos);
        EXPECT_EQ(err.str().find("PRIVATE_WORLD_DESC"), std::string::npos);
        EXPECT_EQ(err.str().find("PRIVATE_FILE.obj"), std::string::npos);
        EXPECT_EQ(err.str().find("#1106"), std::string::npos);
        EXPECT_EQ(err.str().find(root.string()), std::string::npos);
        EXPECT_TRUE(disk::is_empty(root / "output"));
        EXPECT_EQ(snapshot_tree(root / "lib"), before);
    }

    TEST_F(CatalogObjectsTest, RefusesAWorldFileOrFolderThatIsALink)
    {
        const std::vector<std::string> linked_paths { "lib/world/obj/11.obj", "lib/world/obj" };
        for (const std::string& path : linked_paths) {
            SCOPED_TRACE(path);
            const disk::path original = root / path;
            const disk::path moved = root / "moved";
            std::error_code error;
            disk::rename(original, moved, error);
            ASSERT_FALSE(error) << error.message();
            if (disk::is_directory(moved, error)) {
                disk::create_directory_symlink(moved, original, error);
            } else {
                disk::create_symlink(moved, original, error);
            }
            if (error) {
                GTEST_SKIP() << "This host does not allow links: " << error.message();
            }

            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool(base_args("all"), out, err), EXIT_CODE_FAILURE);
            EXPECT_NE(err.str().find("WORLD_LOAD_FAILED"), std::string::npos) << err.str();
            EXPECT_TRUE(disk::is_empty(root / "output", error));
            ASSERT_TRUE(disk::remove(original, error)) << error.message();
            disk::rename(moved, original, error);
            ASSERT_FALSE(error) << error.message();
        }
    }

    TEST_F(CatalogObjectsTest, MatchesGoldenCatalogHtmlOfflineAndLeavesSourceUntouched)
    {
        const std::string objects = "#4512\nbase weapon~\ntext 4512~\n~\n~\n"
                                    "5 0 0\n7 0 0 2 0\n5 100 -1\n0 0 4 0 0\n"
                                    "A\n18 2\n"
                                    "#4513\nskin own~\ntext 4513~\n~\n~\n"
                                    "0 0 0\n0 0 0 0 0\n0 250 -1\n0 0 0 0 0 4512 1\n"
                                    "#4514\nskin~\ntext 4514~\n~\n~\n"
                                    "0 0 0\n0 0 0 0 0\n0 0 -1\n0 0 0 0 0 4512 0\n"
                                    "#4600\nkey~\ntext 4600~\n~\n~\n"
                                    "18 0 0\n0 0 0 0 0\n0 0 -1\n0 0 0 0 0\n"
                                    "#99999\n";
        write_file_bytes(root / "lib/world/obj/11.obj", objects);
        const std::map<std::string, std::string> before = snapshot_tree(root / "lib");

        std::ostringstream out;
        std::ostringstream err;
        ASSERT_EQ(run_rotstool(base_args("all"), out, err), EXIT_CODE_SUCCESS) << err.str();
        EXPECT_EQ(out.str(), "tables=2 entries=4 problems=0 matches=0\n");
        std::string expected(catalog_html::HEADER);
        expected.append(catalog_html::WEAPONS);
        expected.append(catalog_html::KEYS);
        expected.append(catalog_html::FOOTER);
        EXPECT_EQ(bytes("output/objects.html"), expected);
        EXPECT_EQ(snapshot_tree(root / "lib"), before);

        // Problem parent + gizmo skin matches golden KEYS + PROBLEMS page.
        const std::string broken = "#4512\nbase weapon~\ntext 4512~\n~\n~\n"
                                   "5 0 0\n7 0 12 2 0\n5 100 -1\n0 0 4 0 0\n"
                                   "A\n18 2\n"
                                   "#4513\nskin own~\ntext 4513~\n~\n~\n"
                                   "0 0 0\n0 0 0 0 0\n0 250 -1\n0 0 0 0 0 4512 1\n"
                                   "#4514\nskin~\ngizmo~\n~\n~\n"
                                   "0 0 0\n0 0 0 0 0\n0 0 -1\n0 0 0 0 0 4512 0\n"
                                   "#4600\nkey~\ntext 4600~\n~\n~\n"
                                   "18 0 0\n0 0 0 0 0\n0 0 -1\n0 0 0 0 0\n"
                                   "#99999\n";
        write_file_bytes(root / "lib/world/obj/11.obj", broken);
        std::ostringstream out2;
        std::ostringstream err2;
        ASSERT_EQ(run_rotstool({ "catalog", "objects",
                                   "--lib", (root / "lib").string(),
                                   "--output", (root / "output/problems.html").string(),
                                   "all" },
                      out2, err2),
            EXIT_CODE_SUCCESS)
            << err2.str();
        EXPECT_EQ(out2.str(), "tables=1 entries=1 problems=1 matches=0\n");
        std::string expected_broken(catalog_html::HEADER);
        expected_broken.append(catalog_html::KEYS);
        expected_broken.append(catalog_html::PROBLEMS);
        expected_broken.append(catalog_html::FOOTER);
        EXPECT_EQ(bytes("output/problems.html"), expected_broken);
    }

    TEST_F(CatalogObjectsTest, GroupsDuplicateVnumSkinsOffline)
    {
        std::string rings;
        for (int index = 0; index < 12; ++index) {
            const int vnum = (index == 5) ? 5004 : (5000 + index);
            const int level = (index == 5) ? 20 : 0;
            const int skin_base = (index == 6) ? 5004 : ((index == 11) ? 9999 : 0);
            rings += "#" + std::to_string(vnum) + "\nring~\nring " + std::to_string(index)
                + "~\n~\n~\n26 0 0\n" + std::to_string(100 + index)
                + " 0 0 0 0\n0 0 -1\n" + std::to_string(level) + " 0 0 0 0 "
                + std::to_string(skin_base) + " 0\n";
        }
        rings += "#99999\n";
        write_file_bytes(root / "lib/world/obj/11.obj", rings);

        std::ostringstream out;
        std::ostringstream err;
        // WorldCompiler::apply_skins() demotes ring 11 (unresolved skin_base=9999) to a plain
        // keyring before rendering, so all 12 definitions appear offline (whereas live unit tests
        // mutate skin_base after boot).
        ASSERT_EQ(run_rotstool(base_args("keyring"), out, err), EXIT_CODE_SUCCESS) << err.str();
        EXPECT_EQ(out.str(), "tables=1 entries=12 problems=0 matches=1\n");
        const std::string html = bytes("output/objects.html");
        const std::size_t parent = html.find("<TD ALIGN=LEFT> ring 5 </TD>\n         <TD> 105 </TD>");
        const std::size_t skin = html.find("&nbsp;&nbsp;- ring 6 <I>(#5004)</I>");
        const std::size_t namesake = html.find("<TD ALIGN=LEFT> ring 4 </TD>\n         <TD> 104 </TD>");
        ASSERT_NE(namesake, std::string::npos);
        EXPECT_LT(parent, skin);
        EXPECT_LT(skin, namesake);
        EXPECT_NE(html.find("ring 11"), std::string::npos);
    }

    TEST_F(CatalogObjectsTest, RejectsRelativePathsTraversalOverlapAndMissingLib)
    {
        const std::vector<std::vector<std::string>> unsafe {
            { "catalog", "objects", "--lib", "lib", "--output", (root / "output/a.html").string(), "all" },
            { "catalog", "objects", "--lib", (root / "lib").string(), "--output", "out/a.html", "all" },
            { "catalog", "objects", "--lib", (root / "lib").string(),
                "--output", (root / "output/../lib/escape.html").string(), "all" },
        };
        for (const std::vector<std::string>& args : unsafe) {
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool(args, out, err), EXIT_CODE_FAILURE);
            EXPECT_TRUE(out.str().empty());
        }

        // Bare filename, trailing slash, and .. leaf are rejected as usage errors.
        for (const std::string& bad_out : { std::string("out.html"), (root / "output/").string(),
                 (root / "output/..").string() }) {
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool({ "catalog", "objects",
                                       "--lib", (root / "lib").string(), "--output", bad_out, "all" },
                          out, err),
                EXIT_CODE_USAGE);
        }

        // Missing --lib directory reports SOURCE_NOT_AVAILABLE.
        {
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool({ "catalog", "objects",
                                       "--lib", (root / "no-such-lib").string(),
                                       "--output", (root / "output/a.html").string(), "all" },
                          out, err),
                EXIT_CODE_FAILURE);
            EXPECT_NE(err.str().find("SOURCE_NOT_AVAILABLE"), std::string::npos);
        }
    }

    TEST_F(CatalogObjectsTest, ListsOddWeaponAndAffectObjectsInProblemTableWithoutAborting)
    {
        std::ofstream obj(root / "lib/world/obj/11.obj", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(obj.is_open());
        obj << "#1106\nkey brass~\na brass key~\nA brass key lies here.~\n~\n"
               "18 8 1\n0 0 0 0 0\n5 10 -1\n1 0 4 0 0\n"
               "#1107\nSECRET_SWORD~\nSECRET_DESC~\nA secret sword.~\n~\n"
               "5 0 1\n0 0 0 2 0\n-100 10 -1\n1 0 4 0 0\n"
               "#1108\nbad affect key~\na weird key~\nA weird key.~\n~\n"
               "18 8 1\n0 0 0 0 0\n5 10 -1\n1 0 4 0 0\n"
               "A\n41 5\n"
               "#99999\n";
        obj.close();

        std::ostringstream out;
        std::ostringstream err;
        ASSERT_EQ(run_rotstool(base_args("all"), out, err), EXIT_CODE_SUCCESS) << err.str();
        EXPECT_EQ(out.str(), "tables=1 entries=1 problems=2 matches=0\n");
        EXPECT_TRUE(err.str().empty());
        const std::string html = bytes("output/objects.html");
        EXPECT_NE(html.find("a brass key"), std::string::npos);
        EXPECT_NE(html.find("Problem Objects"), std::string::npos);
        EXPECT_NE(html.find("weapon weight -100 is not positive"), std::string::npos);
        EXPECT_NE(html.find("affect location 41 is not supported"), std::string::npos);
    }

    TEST_F(CatalogObjectsTest, RefusesExistingOutputNonPrivateParentOverlapAndSymlinks)
    {
        // Pre-existing file is preserved.
        std::ofstream existing(root / "output/objects.html", std::ios::binary);
        existing << "preserve";
        existing.close();
        {
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool(base_args("all"), out, err), EXIT_CODE_FAILURE);
            EXPECT_NE(err.str().find("OUTPUT_ALREADY_EXISTS"), std::string::npos);
            EXPECT_EQ(bytes("output/objects.html"), "preserve");
        }
        ASSERT_TRUE(disk::remove(root / "output/objects.html"));

        // Output inside source lib is refused.
        {
            std::error_code error;
            disk::permissions(root / "lib", disk::perms::owner_all, error);
            ASSERT_FALSE(error);
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool({ "catalog", "objects",
                                       "--lib", (root / "lib").string(),
                                       "--output", (root / "lib/objects.html").string(),
                                       "all" },
                          out, err),
                EXIT_CODE_FAILURE);
            EXPECT_NE(err.str().find("OUTPUT_INSIDE_SOURCE"), std::string::npos);
        }

#ifndef _WIN32
        // Group-readable parent is refused.
        {
            std::error_code error;
            disk::permissions(root / "output", disk::perms::owner_all | disk::perms::group_read, error);
            ASSERT_FALSE(error);
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool(base_args("all"), out, err), EXIT_CODE_FAILURE);
            EXPECT_NE(err.str().find("PRIVATE_DIRECTORY_REQUIRED"), std::string::npos);
            disk::permissions(root / "output", disk::perms::owner_all, error);
        }

        // Symlink along output path is refused.
        {
            std::error_code error;
            disk::create_directory_symlink(root / "output", root / "output-link", error);
            ASSERT_FALSE(error);
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool({ "catalog", "objects",
                                       "--lib", (root / "lib").string(),
                                       "--output", (root / "output-link/objects.html").string(),
                                       "all" },
                          out, err),
                EXIT_CODE_FAILURE);
            EXPECT_NE(err.str().find("UNSAFE_OR_SYMLINK_PATH"), std::string::npos);
        }

        // Symlinked ancestor above --lib and --output parent succeeds (e.g., macOS /tmp).
        {
            std::error_code error;
            const disk::path real_base = root / "real-base";
            disk::create_directory(real_base, error);
            ASSERT_FALSE(error);
            disk::copy(root / "lib", real_base / "lib", disk::copy_options::recursive, error);
            ASSERT_FALSE(error);
            disk::create_directory(real_base / "out", error);
            ASSERT_FALSE(error);
            disk::permissions(real_base / "out", disk::perms::owner_all, error);
            ASSERT_FALSE(error);
            disk::create_directory_symlink(real_base, root / "alias-base", error);
            ASSERT_FALSE(error);
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool({ "catalog", "objects",
                                       "--lib", (root / "alias-base/lib").string(),
                                       "--output", (root / "alias-base/out/objects.html").string(),
                                       "all" },
                          out, err),
                EXIT_CODE_SUCCESS)
                << err.str();
            EXPECT_TRUE(disk::exists(real_base / "out/objects.html"));
        }
#endif
    }

    TEST_F(CatalogObjectsTest, HandlesLateCollisionUnsupportedLinksAndRivalLeafBeforeRollback)
    {
        const std::vector<std::string> args {
            "--lib", (root / "lib").string(),
            "--output", (root / "output/objects.html").string(),
            "all"
        };

        // Late collision right before hard link preserves rival and cleans staging.
        {
            CatalogFaults faults;
            faults.before_link = [](const disk::path& target) {
                std::ofstream rival(target, std::ios::binary);
                rival << "rival";
            };
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_with_faults(args, out, err, faults), EXIT_CODE_FAILURE);
            EXPECT_EQ(with_staging_name_masked(err.str()),
                "ERROR catalog objects stage=publish item=output reason=OUTPUT_ALREADY_EXISTS\n");
            EXPECT_EQ(bytes("output/objects.html"), "rival");
            EXPECT_FALSE(has_staging_residue(root / "output"));
            ASSERT_TRUE(disk::remove(root / "output/objects.html"));
        }

        // Unsupported hard links fail closed with no published output and clean staging.
        {
            CatalogFaults faults;
            faults.link_error = std::errc::operation_not_supported;
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_with_faults(args, out, err, faults), EXIT_CODE_FAILURE);
            EXPECT_EQ(with_staging_name_masked(err.str()),
                "ERROR catalog objects stage=publish item=output reason=HARD_LINK_FAILED\n");
            EXPECT_FALSE(present("output/objects.html"));
            EXPECT_FALSE(has_staging_residue(root / "output"));
        }

        // In-place corruption of the linked inode must be caught against expected bytes.
        {
            CatalogFaults faults;
            faults.after_link = [](const disk::path& target) {
                std::ofstream corrupt(target, std::ios::binary | std::ios::app);
                corrupt << "corrupt";
            };
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_with_faults(args, out, err, faults), EXIT_CODE_FAILURE);
            EXPECT_EQ(with_staging_name_masked(err.str()),
                "ERROR catalog objects stage=verify item=output reason=READBACK_VERIFICATION_FAILED\n");
            EXPECT_FALSE(present("output/objects.html"));
            EXPECT_FALSE(has_staging_residue(root / "output"));
        }

        // Corrupted readback rolls back only our own matching hard link.
        {
            CatalogFaults faults;
            faults.readback_fails = true;
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_with_faults(args, out, err, faults), EXIT_CODE_FAILURE);
            EXPECT_EQ(with_staging_name_masked(err.str()),
                "ERROR catalog objects stage=verify item=output reason=READBACK_VERIFICATION_FAILED\n");
            EXPECT_FALSE(present("output/objects.html"));
            EXPECT_FALSE(has_staging_residue(root / "output"));
        }

        // Rival replacing the published leaf before rollback must NOT be deleted.
        {
            CatalogFaults faults;
            faults.after_link = [](const disk::path& target) {
                std::error_code error;
                disk::remove(target, error);
                std::ofstream rival(target, std::ios::binary);
                rival << "replacement-rival";
            };
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_with_faults(args, out, err, faults), EXIT_CODE_FAILURE);
            EXPECT_EQ(with_staging_name_masked(err.str()),
                "ERROR catalog objects stage=verify item=output reason=READBACK_VERIFICATION_FAILED"
                " recovery=output_changed_leave_for_manual_recovery\n");
            EXPECT_EQ(bytes("output/objects.html"), "replacement-rival");
            EXPECT_FALSE(has_staging_residue(root / "output"));
            ASSERT_TRUE(disk::remove(root / "output/objects.html"));
        }

        // Dual failure: rival replaces leaf AND staging cleanup fails; both advisories appear.
        {
            CatalogFaults faults;
            faults.after_link = [](const disk::path& target) {
                std::error_code error;
                disk::remove(target, error);
                std::ofstream rival(target, std::ios::binary);
                rival << "replacement-rival";
            };
            faults.staging_removal_fails = true;
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_with_faults(args, out, err, faults), EXIT_CODE_FAILURE);
            EXPECT_EQ(with_staging_name_masked(err.str()),
                "ERROR catalog objects stage=verify item=output reason=READBACK_VERIFICATION_FAILED"
                " recovery=output_changed_leave_for_manual_recovery; remove .rots-catalog-* manually\n");
            EXPECT_EQ(bytes("output/objects.html"), "replacement-rival");
            ASSERT_TRUE(disk::remove(root / "output/objects.html"));
            std::error_code cleanup_err;
            for (const disk::directory_entry& entry : disk::directory_iterator(root / "output", cleanup_err)) {
                disk::remove_all(entry.path(), cleanup_err);
            }
        }

        // Cleanup failure after verified publication still exits 0 with warning and no-retry advice.
        {
            CatalogFaults faults;
            faults.staging_removal_fails = true;
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_with_faults(args, out, err, faults), EXIT_CODE_SUCCESS);
            EXPECT_NE(out.str().find("tables=1 entries=1 problems=0 matches=0"), std::string::npos);
            EXPECT_EQ(with_staging_name_masked(err.str()),
                "WARNING catalog objects stage=cleanup item=.rots-catalog-*"
                " reason=STAGING_CLEANUP_FAILED recovery=Verified output kept; remove"
                " .rots-catalog-* manually without retrying.\n");
            EXPECT_NE(bytes("output/objects.html").find("a brass key"), std::string::npos);
            EXPECT_TRUE(has_staging_residue(root / "output"));
        }
    }

    TEST_F(CatalogObjectsTest, ReportsAnOutputThatVanishedBeforeVerification)
    {
        CatalogFaults faults;
        faults.after_link = [](const disk::path& target) {
            std::error_code error;
            disk::remove(target, error);
        };
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_with_faults({ "--lib", (root / "lib").string(), "--output",
                                      (root / "output/objects.html").string(), "all" },
                      out, err, faults),
            EXIT_CODE_FAILURE);
        EXPECT_EQ(with_staging_name_masked(err.str()),
            "ERROR catalog objects stage=verify item=output reason=READBACK_VERIFICATION_FAILED"
            " recovery=output_changed_leave_for_manual_recovery\n");
        EXPECT_TRUE(disk::is_empty(root / "output"));
    }

    TEST_F(CatalogObjectsTest, NamesTheStagingFolderWhenALateCollisionLeavesItBehind)
    {
        CatalogFaults faults;
        faults.link_error = std::errc::file_exists;
        faults.staging_removal_fails = true;
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_with_faults({ "--lib", (root / "lib").string(), "--output",
                                      (root / "output/objects.html").string(), "all" },
                      out, err, faults),
            EXIT_CODE_FAILURE);
        EXPECT_EQ(with_staging_name_masked(err.str()),
            "ERROR catalog objects stage=publish item=output reason=OUTPUT_ALREADY_EXISTS"
            " recovery=remove .rots-catalog-* manually\n");
        EXPECT_TRUE(has_staging_residue(root / "output"));
    }

    TEST_F(CatalogObjectsTest, ReportsAnUnverifiedOutputThatCannotBeRemoved)
    {
        CatalogFaults faults;
        faults.readback_fails = true;
        faults.output_removal_fails = true;
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_with_faults(args_for("objects.html"), out, err, faults), EXIT_CODE_FAILURE);
        EXPECT_EQ(err.str(),
            "ERROR catalog objects stage=verify item=output reason=READBACK_VERIFICATION_FAILED"
            " recovery=partial_output_remains_inspect_manually\n");
        EXPECT_TRUE(present("output/objects.html"));
        EXPECT_FALSE(has_staging_residue(root / "output"));
    }

    TEST_F(CatalogObjectsTest, NamesTheStagingStepThatFailed)
    {
        // Reports no new folder without saying why, as a rival's folder can on some platforms.
        class UnconfirmedFolder final : public publication::PublicationOps {
            bool create_directory(const disk::path&, std::error_code& out_error) const noexcept override
            {
                out_error.clear();
                return false;
            }
        };
        // Claims to have made the staging folder, so the staged file cannot be opened.
        class MissingFolder final : public publication::PublicationOps {
            bool create_directory(const disk::path&, std::error_code& out_error) const noexcept override
            {
                out_error.clear();
                return true;
            }
            void set_permissions(const disk::path&, disk::perms,
                std::error_code& out_error) const noexcept override
            {
                out_error.clear();
            }
        };
        // Refuses to restrict the staged file, but not its folder.
        class UnrestrictableFile final : public publication::PublicationOps {
            void set_permissions(const disk::path& path, disk::perms mode,
                std::error_code& out_error) const noexcept override
            {
                if (path.filename() == "objects.html") {
                    out_error = std::make_error_code(std::errc::operation_not_permitted);
                    return;
                }
                PublicationOps::set_permissions(path, mode, out_error);
            }
        };
        const auto expect_failure = [this](const publication::PublicationOps& ops,
                                        const std::string& item_and_reason) {
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_catalog_objects_with_ops(args_for("objects.html"), out, err, ops),
                EXIT_CODE_FAILURE);
            EXPECT_EQ(err.str(), "ERROR catalog objects stage=stage " + item_and_reason + "\n");
            EXPECT_TRUE(disk::is_empty(root / "output"));
        };
        expect_failure(UnconfirmedFolder(), "item=directory reason=STAGING_CREATE_FAILED");
        expect_failure(MissingFolder(), "item=file reason=STAGING_OPEN_FAILED");
        expect_failure(UnrestrictableFile(), "item=file reason=STAGING_PERMISSION_FAILED");
    }

    TEST_F(CatalogObjectsTest, NamesTheStagingFolderWhenAFailedStageLeavesItBehind)
    {
        // Can neither restrict the staged file nor remove anything.
        class StuckStaging final : public publication::PublicationOps {
            void set_permissions(const disk::path& path, disk::perms mode,
                std::error_code& out_error) const noexcept override
            {
                if (path.filename() == "objects.html") {
                    out_error = std::make_error_code(std::errc::operation_not_permitted);
                    return;
                }
                PublicationOps::set_permissions(path, mode, out_error);
            }
            bool remove(const disk::path&, std::error_code& out_error) const noexcept override
            {
                out_error = std::make_error_code(std::errc::permission_denied);
                return false;
            }
        };
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_catalog_objects_with_ops(args_for("objects.html"), out, err, StuckStaging()),
            EXIT_CODE_FAILURE);
        EXPECT_EQ(with_staging_name_masked(err.str()),
            "ERROR catalog objects stage=stage item=file reason=STAGING_PERMISSION_FAILED"
            " recovery=remove .rots-catalog-* manually\n");
        EXPECT_TRUE(has_staging_residue(root / "output"));
    }

#ifndef _WIN32
    TEST_F(CatalogObjectsTest, RefusesAnOutputNameThatHoldsABackslash)
    {
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_catalog_objects(args_for("bad\\name.html"), out, err), EXIT_CODE_FAILURE);
        EXPECT_EQ(err.str(),
            "ERROR catalog objects stage=preflight item=path reason=UNSAFE_OR_SYMLINK_PATH\n");
        EXPECT_TRUE(disk::is_empty(root / "output"));

        // Without a folder it stays a usage error, like any other bare name.
        std::ostringstream usage;
        EXPECT_EQ(run_catalog_objects({ "--lib", (root / "lib").string(), "--output",
                                          "bad\\name.html", "all" },
                      out, usage),
            EXIT_CODE_USAGE);
    }

    TEST_F(CatalogObjectsTest, OnlyARealOwnerOnlyFolderCountsAsPrivate)
    {
        std::error_code error;
        disk::create_directory_symlink(root / "output", root / "output-link", error);
        ASSERT_FALSE(error) << error.message();
        write_file_bytes(root / "file", "private");
        disk::permissions(root / "file", disk::perms::owner_read, error);
        ASSERT_FALSE(error) << error.message();
        EXPECT_TRUE(is_private_directory(root / "output"));
        EXPECT_FALSE(is_private_directory(root / "output-link"));
        EXPECT_FALSE(is_private_directory(root / "file"));
        EXPECT_FALSE(is_private_directory(root / "missing"));
        disk::permissions(root / "output", disk::perms::owner_all | disk::perms::others_exec, error);
        EXPECT_FALSE(is_private_directory(root / "output"));
    }

    TEST_F(CatalogObjectsTest, AcceptsAnOutputFolderThatHoldsTheSourceLib)
    {
        std::error_code error;
        disk::permissions(root, disk::perms::owner_all, error);
        ASSERT_FALSE(error) << error.message();
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_rotstool({ "catalog", "objects", "--lib", (root / "lib").string(),
                                   "--output", (root / "objects.html").string(), "all" },
                      out, err),
            EXIT_CODE_SUCCESS)
            << err.str();
        EXPECT_TRUE(present("objects.html"));
    }

    TEST_F(CatalogObjectsTest, RefusesAnOutputParentThatIsMissingOrIsAPrivateFile)
    {
        write_file_bytes(root / "file-parent", "not a folder");
        std::error_code error;
        disk::permissions(root / "file-parent",
            disk::perms::owner_read | disk::perms::owner_write, error);
        ASSERT_FALSE(error) << error.message();
        for (const char* parent : { "missing-parent", "file-parent" }) {
            std::ostringstream out;
            std::ostringstream err;
            EXPECT_EQ(run_rotstool({ "catalog", "objects", "--lib", (root / "lib").string(),
                                       "--output", (root / parent / "objects.html").string(),
                                       "all" },
                          out, err),
                EXIT_CODE_FAILURE);
            EXPECT_EQ(err.str(),
                "ERROR catalog objects stage=preflight item=output"
                " reason=PRIVATE_DIRECTORY_REQUIRED\n")
                << parent;
        }
    }
#endif

} // namespace
} // namespace rotstool
