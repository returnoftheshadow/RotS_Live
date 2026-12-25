#include "rots/storage_fs/world_files.h"
#include "rots/world_codecs/world_codec.h"
#include <algorithm>
#include <set>

namespace rots::storage_fs {
using namespace storage_ports;
using namespace persistence_dto;
namespace {
    using Key = WorldDefinitionStore::DocumentKey;

    // Directory name and file extension of a format, or empty for an unknown one.
    std::string_view suffix(WorldFormat format)
    {
        switch (format) {
        case WorldFormat::ROOMS:
            return "wld";
        case WorldFormat::MOBILES:
            return "mob";
        case WorldFormat::OBJECTS:
            return "obj";
        case WorldFormat::ZONES:
            return "zon";
        case WorldFormat::SHOPS:
            return "shp";
        case WorldFormat::SCRIPTS:
            return "scr";
        case WorldFormat::MUDLLE:
            return "mdl";
        }
        return { };
    }

    // True when document holds the file type matching format.
    bool matches(WorldFormat format, const WorldDocument& document)
    {
        switch (format) {
        case WorldFormat::ROOMS:
            return std::holds_alternative<WorldFileDocument<WorldRoomDef>>(document);
        case WorldFormat::MOBILES:
            return std::holds_alternative<WorldFileDocument<WorldMobDef>>(document);
        case WorldFormat::OBJECTS:
            return std::holds_alternative<WorldFileDocument<WorldObjDef>>(document);
        case WorldFormat::ZONES:
            return std::holds_alternative<WorldFileDocument<WorldZoneDef>>(document);
        case WorldFormat::SHOPS:
            return std::holds_alternative<WorldFileDocument<WorldShopDef>>(document);
        case WorldFormat::SCRIPTS:
            return std::holds_alternative<WorldFileDocument<WorldScriptDef>>(document);
        case WorldFormat::MUDLLE:
            return std::holds_alternative<WorldFileDocument<WorldMudlleDef>>(document);
        }
        return false;
    }

    // True for a plain file name of letters, digits, '_' and '-' with the format's extension.
    bool valid(const Key& key)
    {
        const std::string_view extension = suffix(key.format);
        const std::size_t dot = key.entry.find('.');
        if (extension.empty() || dot == key.entry.npos || dot == 0
            || key.entry.substr(dot + 1) != extension) {
            return false;
        }
        const auto end = key.entry.begin() + dot;
        return std::all_of(key.entry.begin(), end, [](char value) -> bool {
            return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z')
                || (value >= '0' && value <= '9') || value == '_' || value == '-';
        });
    }

    // Relative directory under world/ holding files of format.
    std::filesystem::path folder(WorldFormat format)
    {
        return std::filesystem::path("world") / suffix(format);
    }

    // Logs a missing or unreadable world file without quoting absolute paths.
    void report_read_failure(diagnostic_log::DiagnosticLogger& diagnostics,
        const std::filesystem::path& path, StoreError error)
    {
        const char* reason = "read failed";
        if (error == StoreError::NOT_FOUND) {
            reason = "file not found";
        }
        diagnostics.log(diagnostic_log::Severity::ERROR, path.generic_string() + ": " + reason);
    }

    // Logs a parse or index validation error with the relative path and byte offset.
    void report_problem(diagnostic_log::DiagnosticLogger& diagnostics,
        const std::filesystem::path& path, std::size_t offset, std::string_view reason)
    {
        diagnostics.log(diagnostic_log::Severity::ERROR,
            path.generic_string() + " at byte " + std::to_string(offset) + ": "
                + std::string(reason));
    }

    // Aborts the batch and returns failure.
    StoreStatus abort_edit(TransactionGuard& batch, StoreError failure)
    {
        batch.abort();
        return StoreStatus::failure(failure);
    }
} // namespace

StoreResult<std::vector<Key>> WorldFiles::index(Format format) const
{
    using Result = StoreResult<std::vector<Key>>;
    const std::string_view extension = suffix(format);
    if (extension.empty()) {
        return Result::failure(StoreError::INVALID_ARGUMENT);
    }
    std::string_view name = "index";
    if (selected == Index::MINI) {
        name = "index.min";
    } else if (selected == Index::NEW) {
        name = "index.new";
    }
    const std::filesystem::path path = folder(format) / name;
    const StoreResult<std::string> bytes = files.read(path);
    if (!bytes) {
        report_read_failure(diagnostics, path, *bytes.error());
        return Result::failure(*bytes.error());
    }
    std::string_view remaining = *bytes.value();
    constexpr std::string_view WHITESPACE = " \t\r\n\v\f";
    std::vector<Key> keys;
    std::set<std::string> names;
    while (true) {
        const std::size_t start = remaining.find_first_not_of(WHITESPACE);
        if (start == remaining.npos) {
            report_problem(diagnostics, path, bytes.value()->size(), "missing index terminator");
            return Result::failure(StoreError::CORRUPT_DATA);
        }
        remaining.remove_prefix(start);
        const std::size_t offset = bytes.value()->size() - remaining.size();
        const std::size_t length = remaining.find_first_of(WHITESPACE);
        const std::string_view token = remaining.substr(0, length);
        remaining.remove_prefix(token.size());
        // Both index_boot passes stop on the first dollar-prefixed token.
        if (token.front() == '$') {
            // The server refuses to boot on any empty index except the shops'.
            if (keys.empty() && format != Format::SHOPS) {
                report_problem(diagnostics, path, offset, "empty index");
                return Result::failure(StoreError::CORRUPT_DATA);
            }
            return Result::success(std::move(keys));
        }
        Key key { format, std::string(token) };
        if (!valid(key)) {
            report_problem(diagnostics, path, offset, "invalid index entry");
            return Result::failure(StoreError::CORRUPT_DATA);
        }
        std::string folded = key.entry;
        for (char& value : folded) {
            if (value >= 'A' && value <= 'Z') {
                value += 'a' - 'A';
            }
        }

        if (!names.insert(std::move(folded)).second) {
            report_problem(diagnostics, path, offset, "duplicate index entry");
            return Result::failure(StoreError::CORRUPT_DATA);
        }
        keys.push_back(std::move(key));
    }
}

StoreResult<WorldDocument> WorldFiles::load(const DocumentKey& key) const
{
    using Result = StoreResult<WorldDocument>;
    if (!valid(key)) {
        return Result::failure(StoreError::INVALID_ARGUMENT);
    }
    const std::filesystem::path path = folder(key.format) / key.entry;
    const StoreResult<std::string> bytes = files.read(path);
    if (!bytes) {
        report_read_failure(diagnostics, path, *bytes.error());
        return Result::failure(*bytes.error());
    }
    const world_codecs::Result<WorldDocument> parsed = world_codecs::parse(key.format, *bytes.value());
    if (!parsed) {
        report_problem(diagnostics, path, parsed.error()->offset, parsed.error()->reason);
        return Result::failure(StoreError::CORRUPT_DATA);
    }
    return Result::success(*parsed.value());
}

StoreStatus WorldFiles::save(
    TransactionGuard& batch, const DocumentKey& key, const WorldDocument& document)
{
    if (!valid(key) || !matches(key.format, document)) {
        return abort_edit(batch, StoreError::INVALID_ARGUMENT);
    }
    const std::filesystem::path target = folder(key.format) / key.entry;
    const StoreResult<std::string> original = files.read_for_update(batch, target);
    if (!original) {
        return abort_edit(batch, *original.error());
    }
    const std::string& source = std::visit(
        [](const auto& file) -> const std::string& { return file.source; }, document);
    if (source != *original.value()) {
        return abort_edit(batch, StoreError::CONFLICT);
    }
    const world_codecs::Result<std::string> encoded = world_codecs::serialize(document);
    if (!encoded) {
        return abort_edit(batch, StoreError::INVALID_ARGUMENT);
    }
    return files.stage(batch, target, *encoded.value(), { FileAccess::PRESERVE });
}
} // namespace rots::storage_fs
