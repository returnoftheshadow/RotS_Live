#include "private_publication.h"

#include "path_boundary.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <utility>

namespace rotstool::publication {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t MAX_STAGE_RESERVE_ATTEMPTS = 8;
constexpr std::array<char, 16> HEX_DIGITS = {'0', '1', '2', '3', '4', '5', '6', '7',
                                             '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};

// Generates a random opaque staging directory name containing no account identifiers.
std::string make_stage_name(std::string_view name_prefix)
{
    std::random_device random_source;
    std::uint64_t high = static_cast<std::uint64_t>(random_source());
    std::uint64_t low = static_cast<std::uint64_t>(random_source());
    std::uint64_t value = (high << 32) ^ low;
    std::string name(name_prefix);
    name.reserve(name_prefix.size() + 16);
    for (int shift = 60; shift >= 0; shift -= 4) {
        name.push_back(HEX_DIGITS[(value >> shift) & 0x0f]);
    }
    return name;
}

// Formats a platform error code safely when present.
std::string describe_error(std::string_view base, std::error_code code) {
    if (!code) {
        return std::string(base);
    }
    return std::string(base) + " (" + code.message() + ")";
}

// Returns true when mode has group or other write bits without the sticky bit.
bool is_unsafe_shared_writable(fs::perms mode) noexcept {
    constexpr fs::perms write_bits = fs::perms::group_write | fs::perms::others_write;
    return (mode & write_bits) != fs::perms::none &&
           (mode & fs::perms::sticky_bit) == fs::perms::none;
}

// Returns true when mode grants any permission to group or others.
bool has_non_owner_access(fs::perms mode) noexcept {
    return (mode & (fs::perms::group_all | fs::perms::others_all)) != fs::perms::none;
}

// True when symlink_status indicates the path does not exist (libstdc++ sets ENOENT).
bool is_not_found(fs::file_status status, std::error_code error) noexcept {
    return error == std::errc::no_such_file_or_directory ||
           (!error && status.type() == fs::file_type::not_found);
}

// Checks every prefix from root down to path for directory type and safe permissions.
// When reject_symlinks is true, symbolic links are rejected at every component (including leaf).
bool check_path_components(const fs::path &absolute_path, const PublicationOps &ops,
                           bool reject_symlinks, fs::file_status &out_leaf_status,
                           PublicationError &out_error) {
    fs::path prefix;
    bool first = true;
    for (const fs::path &component : absolute_path) {
        const std::string text = component.string();
        if (text == ".") {
            continue;
        }
        if (text == "..") {
            out_error = {"boundary", "Path traversal segment '..' is not allowed.", {}};
            return false;
        }
        if (first) {
            prefix = component;
            first = false;
        } else {
            prefix /= component;
        }
        std::error_code error;
        const fs::file_status status = ops.symlink_status(prefix, error);
        if (error) {
            out_error = {"boundary", describe_error("Could not inspect path component.", error),
                         error};
            return false;
        }
        if (status.type() == fs::file_type::not_found) {
            out_error = {"boundary", "Directory does not exist.", {}};
            return false;
        }
        if (reject_symlinks && status.type() == fs::file_type::symlink) {
            out_error = {"boundary", "Symbolic links are not permitted in publication paths.", {}};
            return false;
        }
        if (status.type() != fs::file_type::directory) {
            out_error = {"boundary", "Path component is not a directory.", {}};
            return false;
        }
        const fs::perms mode = status.permissions();
        if (mode == fs::perms::unknown) {
            out_error = {"boundary", "Directory permissions could not be established.", {}};
            return false;
        }
        if (is_unsafe_shared_writable(mode)) {
            out_error = {
                "boundary", "Directory is writable by group or others without sticky bit.", {}};
            return false;
        }
        out_leaf_status = status;
    }
    if (first) {
        out_error = {"boundary", "Path is empty.", {}};
        return false;
    }
    return true;
}

} // namespace

bool PublicationOps::create_directory(const fs::path &path,
                                      std::error_code &out_error) const noexcept {
    out_error.clear();
    return fs::create_directory(path, out_error);
}

void PublicationOps::set_permissions(const fs::path &path, fs::perms mode,
                                     std::error_code &out_error) const noexcept {
    out_error.clear();
    fs::permissions(path, mode, fs::perm_options::replace, out_error);
}

fs::file_status PublicationOps::symlink_status(const fs::path &path,
                                               std::error_code &out_error) const noexcept {
    out_error.clear();
    return fs::symlink_status(path, out_error);
}

void PublicationOps::create_hard_link(const fs::path &target, const fs::path &link_path,
                                      std::error_code &out_error) const noexcept {
    out_error.clear();
    fs::create_hard_link(target, link_path, out_error);
}

bool PublicationOps::equivalent(const fs::path &first, const fs::path &second,
                                std::error_code &out_error) const noexcept {
    out_error.clear();
    return fs::equivalent(first, second, out_error);
}

bool PublicationOps::remove(const fs::path &path, std::error_code &out_error) const noexcept {
    out_error.clear();
    return fs::remove(path, out_error);
}

bool PublicationOps::is_empty_directory(const fs::path &path,
                                        std::error_code &out_error) const noexcept {
    out_error.clear();
    return fs::is_empty(path, out_error);
}

bool PublicationOps::write_regular_file(const fs::path &path, std::string_view bytes,
                                        fs::perms mode, std::error_code &out_error) const noexcept {
    out_error.clear();
    constexpr std::streamsize stream_limit = std::numeric_limits<std::streamsize>::max();
    if (bytes.size() > static_cast<std::uintmax_t>(stream_limit)) {
        out_error = std::make_error_code(std::errc::file_too_large);
        return false;
    }

    errno = 0;
    std::ofstream output(path, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!output.is_open()) {
        out_error = errno != 0 ? std::error_code(errno, std::generic_category())
                               : std::make_error_code(std::errc::io_error);
        return false;
    }
    if (!bytes.empty()) {
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    output.flush();
    output.close();
    if (!output) {
        out_error = errno != 0 ? std::error_code(errno, std::generic_category())
                               : std::make_error_code(std::errc::io_error);
        return false;
    }

    set_permissions(path, mode, out_error);
    return !out_error;
}

bool PublicationOps::read_regular_file(const fs::path &path, std::string &out_bytes,
                                       std::error_code &out_error) const noexcept {
    out_error.clear();
    out_bytes.clear();

    const fs::file_status status = symlink_status(path, out_error);
    if (out_error) {
        return false;
    }
    if (status.type() == fs::file_type::symlink) {
        out_error = std::make_error_code(std::errc::too_many_symbolic_link_levels);
        return false;
    }
    if (status.type() != fs::file_type::regular) {
        out_error = status.type() == fs::file_type::not_found
                        ? std::make_error_code(std::errc::no_such_file_or_directory)
                        : std::make_error_code(std::errc::invalid_argument);
        return false;
    }

    errno = 0;
    std::ifstream input(path, std::ios::binary | std::ios::in);
    if (!input.is_open()) {
        out_error = errno != 0 ? std::error_code(errno, std::generic_category())
                               : std::make_error_code(std::errc::io_error);
        return false;
    }
    std::array<char, 8192> buffer;
    std::string bytes;
    do {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (input.bad() || (input.fail() && !input.eof())) {
            out_error = errno != 0 ? std::error_code(errno, std::generic_category())
                                   : std::make_error_code(std::errc::io_error);
            return false;
        }
        bytes.append(buffer.data(), static_cast<std::size_t>(input.gcount()));
    } while (!input.eof());
    out_bytes = std::move(bytes);
    return true;
}

bool PublicationOps::list_directory(const fs::path &directory,
                                    std::vector<fs::directory_entry> &out_entries,
                                    std::error_code &out_error) const noexcept {
    out_error.clear();
    out_entries.clear();

    fs::directory_iterator entry(directory, out_error);
    if (out_error) {
        return false;
    }
    const fs::directory_iterator end;
    while (!out_error && entry != end) {
        out_entries.push_back(*entry);
        entry.increment(out_error);
    }
    if (out_error) {
        out_entries.clear();
        return false;
    }
    std::sort(out_entries.begin(), out_entries.end(),
              [](const fs::directory_entry &left, const fs::directory_entry &right) -> bool {
                  return left.path().filename().string() < right.path().filename().string();
              });
    return true;
}

const PublicationOps &PublicationOps::system() {
    static const PublicationOps instance;
    return instance;
}

bool is_safe_single_name(std::string_view name) noexcept {
    if (name.empty() || name == "." || name == "..") {
        return false;
    }
    return name.find('/') == std::string_view::npos && name.find('\\') == std::string_view::npos &&
           name.find('\0') == std::string_view::npos;
}

bool is_safe_relative_path(const fs::path &relative_path) noexcept {
    if (relative_path.empty() || relative_path.is_absolute() || relative_path.has_root_name() ||
        relative_path.has_root_directory()) {
        return false;
    }
    bool saw_component = false;
    for (const fs::path &component : relative_path) {
        if (!is_safe_single_name(component.string())) {
            return false;
        }
        saw_component = true;
    }
    return saw_component;
}

rots::outcome::Outcome<fs::path, PublicationError>
validate_directory_boundary(const fs::path &boundary_dir, const PublicationOps &ops,
                            bool require_owner_only) {
    using Result = rots::outcome::Outcome<fs::path, PublicationError>;
    const paths::BoundaryOptions boundary_options {
        paths::RelativePathPolicy::ALLOW_RELATIVE,
        paths::LeafExistencePolicy::MUST_EXIST,
    };
    const paths::StatusInspector inspect_via_ops =
        [&ops](const fs::path& path, std::error_code& out_error) -> fs::file_status {
        return ops.symlink_status(path, out_error);
    };
    const rots::outcome::Outcome<fs::path, paths::BoundaryError> resolved =
        paths::resolve_boundary_path(boundary_dir, boundary_options, inspect_via_ops);
    if (!resolved) {
        const paths::BoundaryError &boundary_error = *resolved.error();
        const std::string description = describe_error(boundary_error.reason, boundary_error.code);
        return Result::failure({"boundary", description, boundary_error.code});
    }
    fs::path clean_path = *resolved.value();

    fs::file_status leaf_status;
    PublicationError traversal_error;
    if (!check_path_components(clean_path, ops, true, leaf_status, traversal_error)) {
        return Result::failure(std::move(traversal_error));
    }

    const fs::perms mode = leaf_status.permissions();
    if (mode == fs::perms::unknown) {
        return Result::failure({"boundary", "Directory permissions could not be established.", {}});
    }
    if (is_unsafe_shared_writable(mode)) {
        return Result::failure(
            {"boundary", "Directory is writable by group or others without sticky bit.", {}});
    }
    if (require_owner_only && has_non_owner_access(mode)) {
        return Result::failure(
            {"boundary", "Directory permissions must be restricted to the owner.", {}});
    }

    return Result::success(std::move(clean_path));
}

std::string format_cleanup_warning(std::string_view command_prefix, const CleanupReport &report) {
    std::ostringstream out;
    out << command_prefix << "cleanup warning: output was verified and preserved, "
        << "but leftover staging entry '" << report.safe_locator << "' could not be removed";
    if (!report.residue.empty()) {
        out << " (";
        for (std::size_t index = 0; index < report.residue.size(); ++index) {
            if (index > 0) {
                out << "; ";
            }
            out << report.residue[index];
        }
        out << ")";
    }
    out << ". Remove the staging entry manually; do not retry the operation.";
    return out.str();
}

std::string format_recovery_advice(const CleanupReport &report) {
    if (report.clean) {
        return {};
    }
    std::ostringstream out;
    out << "Manual cleanup required for '" << report.safe_locator << "'";
    if (!report.residue.empty()) {
        out << ": ";
        for (std::size_t index = 0; index < report.residue.size(); ++index) {
            if (index > 0) {
                out << "; ";
            }
            out << report.residue[index];
        }
    }
    out << ". Inspect the destination before retrying.";
    return out.str();
}

PrivateStaging::PrivateStaging(PrivateStaging &&other) noexcept
    : ops(std::exchange(other.ops, nullptr)), staging_dir(std::move(other.staging_dir)),
      locator(std::move(other.locator)), staged_files(std::move(other.staged_files)),
      pre_created_dirs(std::move(other.pre_created_dirs)),
      claimed_dirs(std::move(other.claimed_dirs)),
      published_links(std::move(other.published_links)),
      staging_owned(std::exchange(other.staging_owned, false)),
      finished(std::exchange(other.finished, true)) {}

PrivateStaging &PrivateStaging::operator=(PrivateStaging &&other) noexcept {
    if (this == &other) {
        return *this;
    }
    if (!finished && staging_owned && published_links.empty() && ops != nullptr) {
        (void)rollback();
    }
    ops = std::exchange(other.ops, nullptr);
    staging_dir = std::move(other.staging_dir);
    locator = std::move(other.locator);
    staged_files = std::move(other.staged_files);
    pre_created_dirs = std::move(other.pre_created_dirs);
    claimed_dirs = std::move(other.claimed_dirs);
    published_links = std::move(other.published_links);
    staging_owned = std::exchange(other.staging_owned, false);
    finished = std::exchange(other.finished, true);
    return *this;
}

PrivateStaging::~PrivateStaging() {
    if (!finished && staging_owned && published_links.empty() && ops != nullptr) {
        (void)rollback();
    }
}

rots::outcome::Outcome<std::monostate, PublicationError>
PrivateStaging::reserve(const fs::path& parent_dir, const PublicationOps& operations,
    std::string_view name_prefix)
{
    using Result = rots::outcome::Outcome<std::monostate, PublicationError>;
    if (staging_owned) {
        return Result::failure({"stage_reserve", "Staging instance already reserved.", {}});
    }
    for (std::size_t attempt = 0; attempt < MAX_STAGE_RESERVE_ATTEMPTS; ++attempt) {
        const std::string name = make_stage_name(name_prefix);
        const fs::path candidate = parent_dir / name;
        std::error_code error;
        const bool created = operations.create_directory(candidate, error);
        if (!created) {
            if (error == std::errc::file_exists) {
                continue;
            }
            if (!error) {
                return Result::failure(
                    {"stage_reserve",
                     "Staging directory creation did not report a newly created directory.",
                     {}});
            }
            return Result::failure({"stage_reserve",
                                    describe_error("Could not reserve staging directory.", error),
                                    error});
        }
        if (error) {
            return Result::failure({"stage_reserve",
                                    describe_error("Could not reserve staging directory.", error),
                                    error});
        }

        operations.set_permissions(candidate, fs::perms::owner_all, error);
        if (error) {
            std::error_code remove_error;
            (void)operations.remove(candidate, remove_error);
            return Result::failure(
                {"stage_permissions",
                 describe_error("Could not restrict staging directory permissions.", error),
                 error});
        }

        ops = &operations;
        staging_dir = candidate;
        locator = name;
        staging_owned = true;
        finished = false;
        return Result::success({});
    }
    return Result::failure(
        {"stage_reserve", "Could not allocate a unique staging directory name.", {}});
}

PrivateStaging::StagedFile *PrivateStaging::find_staged(std::string_view name) noexcept {
    for (StagedFile &entry : staged_files) {
        if (entry.name == name) {
            return &entry;
        }
    }
    return nullptr;
}

rots::outcome::Outcome<fs::path, PublicationError>
PrivateStaging::prepare_file(std::string_view staged_name) {
    using Result = rots::outcome::Outcome<fs::path, PublicationError>;
    if (!staging_owned || finished || ops == nullptr) {
        return Result::failure({"stage_prepare", "Staging directory is not active.", {}});
    }
    if (!is_safe_single_name(staged_name)) {
        return Result::failure({"stage_prepare", "Invalid staged file name.", {}});
    }
    if (find_staged(staged_name) != nullptr) {
        return Result::failure({"stage_prepare", "Staged file name already registered.", {}});
    }

    const fs::path path = staging_dir / staged_name;
    staged_files.push_back({std::string(staged_name), path, false});
    return Result::success(path);
}

rots::outcome::Outcome<fs::path, PublicationError>
PrivateStaging::seal_file(std::string_view staged_name) {
    using Result = rots::outcome::Outcome<fs::path, PublicationError>;
    StagedFile *entry = find_staged(staged_name);
    if (entry == nullptr || ops == nullptr) {
        return Result::failure({"stage_seal", "Staged file is not registered.", {}});
    }

    std::error_code error;
    const fs::file_status status = ops->symlink_status(entry->path, error);
    if (error) {
        return Result::failure(
            {"stage_seal", describe_error("Could not inspect staged file.", error), error});
    }
    if (status.type() == fs::file_type::symlink || status.type() != fs::file_type::regular) {
        return Result::failure({"stage_seal", "Staged entry is not a regular file.", {}});
    }

    constexpr fs::perms owner_rw = fs::perms::owner_read | fs::perms::owner_write;
    ops->set_permissions(entry->path, owner_rw, error);
    if (error) {
        return Result::failure(
            {"stage_seal", describe_error("Could not restrict staged file permissions.", error),
             error});
    }
    entry->sealed = true;
    return Result::success(entry->path);
}

rots::outcome::Outcome<fs::path, PublicationError>
PrivateStaging::stage_file(std::string_view staged_name, std::string_view bytes) {
    using Result = rots::outcome::Outcome<fs::path, PublicationError>;
    const Result prepared = prepare_file(staged_name);
    if (!prepared) {
        return prepared;
    }

    std::error_code error;
    constexpr fs::perms owner_rw = fs::perms::owner_read | fs::perms::owner_write;
    if (!ops->write_regular_file(*prepared.value(), bytes, owner_rw, error)) {
        return Result::failure(
            {"stage_write", describe_error("Could not write staged file.", error), error});
    }
    return seal_file(staged_name);
}

rots::outcome::Outcome<std::monostate, PublicationError>
PrivateStaging::claim_directory(const fs::path &path) {
    using Result = rots::outcome::Outcome<std::monostate, PublicationError>;
    if (!staging_owned || finished || ops == nullptr) {
        return Result::failure({"claim", "Staging directory is not active.", {}});
    }

    std::error_code error;
    const bool created = ops->create_directory(path, error);
    if (!created) {
        if (error == std::errc::file_exists) {
            return Result::failure({"claim", "Destination directory already exists.", error});
        }
        if (!error) {
            return Result::failure(
                {"claim",
                 "Destination directory creation did not report a newly created directory.",
                 {}});
        }
        return Result::failure(
            {"claim", describe_error("Could not claim destination directory.", error), error});
    }
    if (error) {
        return Result::failure(
            {"claim", describe_error("Could not claim destination directory.", error), error});
    }

    claimed_dirs.push_back(path);
    ops->set_permissions(path, fs::perms::owner_all, error);
    if (error) {
        return Result::failure(
            {"claim_permissions",
             describe_error("Could not restrict claimed directory permissions.", error), error});
    }
    return Result::success({});
}

void PrivateStaging::adopt_created_directory(const fs::path &path) {
    pre_created_dirs.push_back(path);
}

rots::outcome::Outcome<std::monostate, PublicationError>
PrivateStaging::publish_file(std::string_view staged_name, const fs::path &final_path) {
    using Result = rots::outcome::Outcome<std::monostate, PublicationError>;
    if (!staging_owned || finished || ops == nullptr) {
        return Result::failure({"publish", "Staging directory is not active.", {}});
    }
    StagedFile *entry = find_staged(staged_name);
    if (entry == nullptr || !entry->sealed) {
        return Result::failure({"publish", "Staged file is not sealed for publication.", {}});
    }
    if (final_path.empty() || !is_safe_single_name(final_path.filename().string())) {
        return Result::failure({"publish", "Destination file path is invalid.", {}});
    }

    std::error_code error;
    const fs::file_status staged_status = ops->symlink_status(entry->path, error);
    if (error || staged_status.type() == fs::file_type::symlink ||
        staged_status.type() != fs::file_type::regular) {
        return Result::failure({"publish", "Staged entry is no longer a regular file.", error});
    }

    ops->create_hard_link(entry->path, final_path, error);
    if (error) {
        if (error == std::errc::file_exists) {
            return Result::failure({"publish", "Destination file already exists.", error});
        }
        return Result::failure(
            {"publish", describe_error("Could not publish file without replacement.", error),
             error});
    }

    published_links.push_back({entry->path, final_path, published_links.size() + 1});
    return Result::success({});
}

rots::outcome::Outcome<std::string, PublicationError>
PrivateStaging::read_back(const fs::path& final_path) const
{
    using Result = rots::outcome::Outcome<std::string, PublicationError>;
    const std::string replaced(READBACK_REPLACED);
    const auto link = std::find_if(published_links.begin(), published_links.end(),
        [&final_path](const PublishedLink& published) {
            return published.final_path == final_path;
        });
    if (finished || ops == nullptr || link == published_links.end()) {
        return Result::failure({ replaced, "File was not published by this run.", { } });
    }

    std::error_code error;
    const fs::file_status status = ops->symlink_status(final_path, error);
    if (error || status.type() != fs::file_type::regular) {
        return Result::failure({ replaced, "Published file changed type or is gone.", error });
    }
    const bool same = ops->equivalent(final_path, link->staged_path, error);
    if (error || !same) {
        return Result::failure({ replaced, "Published file no longer matches staged file.", error });
    }

    std::string bytes;
    if (!ops->read_regular_file(final_path, bytes, error)) {
        return Result::failure(
            { "readback", describe_error("Could not read published file.", error), error });
    }
    return Result::success(std::move(bytes));
}

bool PrivateStaging::remove_staged_and_staging_dir(CleanupReport &in_out_report) {
    bool staged_clean = true;
    for (auto it = staged_files.rbegin(); it != staged_files.rend(); ++it) {
        std::error_code error;
        const fs::file_status status = ops->symlink_status(it->path, error);
        if (is_not_found(status, error)) {
            continue;
        }
        if (error) {
            in_out_report.clean = false;
            staged_clean = false;
            in_out_report.residue.push_back(describe_error("Could not inspect staged file", error));
            continue;
        }
        if (status.type() == fs::file_type::symlink || status.type() != fs::file_type::regular) {
            in_out_report.clean = false;
            staged_clean = false;
            in_out_report.residue.push_back("Staged entry changed type and was preserved");
            continue;
        }
        if (!ops->remove(it->path, error) || error) {
            in_out_report.clean = false;
            staged_clean = false;
            in_out_report.residue.push_back(describe_error("Could not remove staged file", error));
        }
    }

    if (!staging_owned) {
        return staged_clean;
    }

    if (!staged_clean) {
        return false;
    }

    std::error_code error;
    const fs::file_status dir_status = ops->symlink_status(staging_dir, error);
    if (is_not_found(dir_status, error)) {
        return true;
    }
    if (error) {
        in_out_report.clean = false;
        in_out_report.residue.push_back(
            describe_error("Could not inspect staging directory", error));
        return false;
    }
    if (dir_status.type() == fs::file_type::symlink ||
        dir_status.type() != fs::file_type::directory) {
        in_out_report.clean = false;
        in_out_report.residue.push_back("Staging directory changed type and was preserved");
        return false;
    }
    const bool empty = ops->is_empty_directory(staging_dir, error);
    if (error || !empty) {
        in_out_report.clean = false;
        in_out_report.residue.push_back(
            error ? describe_error("Could not inspect staging directory contents", error)
                  : "Staging directory contains unexpected entries and was preserved");
        return false;
    }
    if (!ops->remove(staging_dir, error) || error) {
        in_out_report.clean = false;
        in_out_report.residue.push_back(
            describe_error("Could not remove staging directory", error));
        return false;
    }
    return true;
}

CleanupReport PrivateStaging::rollback() {
    CleanupReport report;
    report.safe_locator = locator;
    if (finished || ops == nullptr) {
        return report;
    }
    finished = true;

    bool all_links_removed = true;
    for (auto it = published_links.rbegin(); it != published_links.rend(); ++it) {
        std::error_code error;
        const fs::file_status status = ops->symlink_status(it->final_path, error);
        if (is_not_found(status, error)) {
            report.clean = false;
            report.output_not_ours = true;
            report.residue.push_back("Published file #" + std::to_string(it->ordinal) +
                                     " is gone");
            continue;
        }
        if (error) {
            report.clean = false;
            report.output_not_ours = true;
            all_links_removed = false;
            report.residue.push_back(describe_error(
                "Published file #" + std::to_string(it->ordinal) + " could not be inspected",
                error));
            continue;
        }
        if (status.type() == fs::file_type::symlink || status.type() != fs::file_type::regular) {
            report.clean = false;
            report.output_not_ours = true;
            all_links_removed = false;
            report.residue.push_back("Published file #" + std::to_string(it->ordinal) +
                                     " changed type and was left untouched");
            continue;
        }
        const bool same = ops->equivalent(it->final_path, it->staged_path, error);
        if (error || !same) {
            report.clean = false;
            report.output_not_ours = true;
            all_links_removed = false;
            report.residue.push_back("Published file #" + std::to_string(it->ordinal) +
                                     " no longer matches staged file and was left untouched");
            continue;
        }
        if (!ops->remove(it->final_path, error) || error) {
            report.clean = false;
            report.output_left = true;
            all_links_removed = false;
            report.residue.push_back(describe_error(
                "Published file #" + std::to_string(it->ordinal) + " could not be removed", error));
        }
    }

    report.staging_left = !remove_staged_and_staging_dir(report);

    // Only walk directories upward when nothing blocked removal below them.
    bool stop_dirs = !all_links_removed;
    for (auto it = claimed_dirs.rbegin(); !stop_dirs && it != claimed_dirs.rend(); ++it) {
        std::error_code error;
        const fs::file_status status = ops->symlink_status(*it, error);
        if (is_not_found(status, error)) {
            continue;
        }
        if (error || status.type() == fs::file_type::symlink ||
            status.type() != fs::file_type::directory) {
            report.clean = false;
            report.residue.push_back("Claimed directory changed type and was left untouched");
            stop_dirs = true;
            continue;
        }
        const bool empty = ops->is_empty_directory(*it, error);
        if (error || !empty) {
            report.clean = false;
            report.residue.push_back(
                error ? describe_error("Could not inspect claimed directory", error)
                      : "Claimed directory contains unexpected entries and was left untouched");
            stop_dirs = true;
            continue;
        }
        if (!ops->remove(*it, error) || error) {
            report.clean = false;
            report.residue.push_back(describe_error("Could not remove claimed directory", error));
            stop_dirs = true;
        }
    }

    for (auto it = pre_created_dirs.rbegin(); !stop_dirs && it != pre_created_dirs.rend(); ++it) {
        std::error_code error;
        const fs::file_status status = ops->symlink_status(*it, error);
        if (is_not_found(status, error)) {
            continue;
        }
        if (error || status.type() == fs::file_type::symlink ||
            status.type() != fs::file_type::directory) {
            stop_dirs = true;
            continue;
        }
        const bool empty = ops->is_empty_directory(*it, error);
        if (error || !empty) {
            stop_dirs = true;
            continue;
        }
        if (!ops->remove(*it, error) || error) {
            stop_dirs = true;
        }
    }

    return report;
}

CleanupReport PrivateStaging::cleanup_staging() {
    CleanupReport report;
    report.safe_locator = locator;
    if (finished || ops == nullptr) {
        return report;
    }
    finished = true;
    report.staging_left = !remove_staged_and_staging_dir(report);
    return report;
}

} // namespace rotstool::publication
