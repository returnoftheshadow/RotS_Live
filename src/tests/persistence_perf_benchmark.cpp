#include "rots/character_repository/character_repository.h"
#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_fs/player_files.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
namespace disk = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace rots::character_repository;
using namespace rots::persistence_codec;
using namespace rots::persistence_dto;
using namespace rots::storage_fs;
using namespace rots::storage_ports;

constexpr std::size_t CHARACTER_COUNT = 40;
constexpr std::size_t ACCOUNT_COUNT = 10;
constexpr std::size_t CHARACTERS_PER_ACCOUNT = CHARACTER_COUNT / ACCOUNT_COUNT;
constexpr std::size_t MIXED_CLEAN_COUNT = 30;
constexpr std::size_t MIXED_UNKNOWN_COUNT = CHARACTER_COUNT - MIXED_CLEAN_COUNT;
constexpr std::size_t BENCHMARK_ROUNDS = 5;

// Controls whether make_object attaches sample enchantment entries.
enum class EnchantmentMode { NONE, POPULATED };

// Diagnostic logger sink that discards messages during timing runs.
class SilentLogger final : public rots::diagnostic_log::DiagnosticLogger {
public:
    // Discards the log entry without formatting or I/O.
    void log(rots::diagnostic_log::Severity, std::string_view) noexcept override { }
};

// Prototype catalog stub used when benchmarking persistence without world data.
class EmptyCatalog final : public rots::world_catalog::PrototypeCatalog {
public:
    // Always returns null because no world objects are loaded.
    const WorldObjDef* find_object(rots::domain_ids::ObjVnum) const override { return nullptr; }
    // Always returns null because no world mobiles are loaded.
    const WorldMobDef* find_mobile(rots::domain_ids::MobVnum) const override { return nullptr; }
    // Always returns invalid room index -1 because no world rooms are loaded.
    rots::domain_ids::RoomRnum resolve_load_room(rots::domain_ids::RoomVnum) const override
    {
        return rots::domain_ids::RoomRnum { -1 };
    }
};

// Summary statistics (in milliseconds) over one round of per-character timings.
struct TimingStats {
    double total_ms = 0.0; // Sum of all character timings in the round.
    double avg_ms = 0.0; // Arithmetic mean per character.
    double max_ms = 0.0; // Slowest single character in the round.
};

// Converts a steady_clock duration into milliseconds.
double to_ms(Clock::duration duration)
{
    return std::chrono::duration<double, std::milli>(duration).count();
}

// Computes total, average, and maximum from per-character millisecond samples.
TimingStats summarize(const std::vector<double>& samples_ms)
{
    TimingStats stats;
    for (double sample : samples_ms) {
        stats.total_ms += sample;
        stats.max_ms = std::max(stats.max_ms, sample);
    }

    if (!samples_ms.empty()) {
        stats.avg_ms = stats.total_ms / static_cast<double>(samples_ms.size());
    }

    return stats;
}

// Returns the median of values (passed by value so callers keep their original order).
double median(std::vector<double> values)
{
    if (values.empty()) {
        return 0.0;
    }

    std::sort(values.begin(), values.end());
    const std::size_t middle_index = values.size() / 2;
    if (values.size() % 2 == 1) {
        return values[middle_index];
    }

    return 0.5 * (values[middle_index - 1] + values[middle_index]);
}

// Aggregates component-wise medians across multiple benchmark rounds.
TimingStats median_stats(const std::vector<TimingStats>& rounds)
{
    std::vector<double> totals;
    std::vector<double> averages;
    std::vector<double> maxes;
    totals.reserve(rounds.size());
    averages.reserve(rounds.size());
    maxes.reserve(rounds.size());
    for (const auto& round : rounds) {
        totals.push_back(round.total_ms);
        averages.push_back(round.avg_ms);
        maxes.push_back(round.max_ms);
    }

    const double total_median = median(std::move(totals));
    const double avg_median = median(std::move(averages));
    const double max_median = median(std::move(maxes));
    return { total_median, avg_median, max_median };
}

// Formats and prints one benchmark timing row.
void print_row(std::string_view label, const TimingStats& stats)
{
    std::cout << std::left << std::setw(42) << label << " total=" << std::fixed
              << std::setprecision(2) << std::setw(8) << stats.total_ms
              << " ms  avg=" << std::setprecision(3) << std::setw(7) << stats.avg_ms
              << " ms  max=" << std::setprecision(3) << std::setw(7) << stats.max_ms << " ms\n";
}

// Appends one character link entry to out_account for lower_name.
void add_character_link(AccountRecord& out_account, const std::string& lower_name)
{
    out_account.characters.push_back(lower_name);
    AccountRecord::Link& link = out_account.character_links.emplace_back();
    link.character_name = lower_name;
    link.character_path = lower_name + ".character.json";
    link.object_path = lower_name + ".objects.json";
    link.exploits_path = lower_name + ".exploits.json";
}

// Builds one deterministic synthetic ObjectRecord derived from seed (a fixture sequence number).
ObjectRecord make_object(std::size_t seed, EnchantmentMode enchantment_mode)
{
    ObjectRecord item;
    item.prototype = rots::domain_ids::ObjVnum { 1000 + static_cast<std::int32_t>(seed % 400) };
    item.values = {
        static_cast<std::int32_t>(seed % 20),
        static_cast<std::int32_t>((seed * 3) % 15),
        static_cast<std::int32_t>((seed * 5) % 12),
        static_cast<std::int32_t>((seed * 7) % 30),
        static_cast<std::int32_t>(seed % 4),
    };
    // Exercise negative signed-32-bit wire mask (bit 31) on a subset of items.
    item.extra_flags = (1u << 6) | (1u << 10);
    if (seed % 5 == 0) {
        item.extra_flags |= (1u << 31);
    }

    if (seed % 3 == 0) {
        item.bitvector = (1u << 1) | (1u << 12);
    } else {
        item.bitvector = 0u;
    }

    item.weight = 150 + static_cast<std::int32_t>((seed * 37) % 800);
    if (seed % 4 == 0) {
        item.timer = -1;
    } else {
        item.timer = static_cast<std::int32_t>(seed % 200);
    }

    item.wear_position = static_cast<std::int32_t>(seed % 23);
    item.loaded_by = rots::domain_ids::PersistentId { 0u };
    item.version = static_cast<std::int32_t>(1 + (seed % 5));
    item.affects[0] = { 18, 2 + static_cast<std::int32_t>(seed % 5), { } };
    item.affects[1] = { 19, 1 + static_cast<std::int32_t>(seed % 3), { } };
    if (enchantment_mode == EnchantmentMode::POPULATED) {
        item.enchants.push_back({ 1, static_cast<std::int32_t>(seed % 3), 4, { } });
        if (seed % 2 == 0) {
            item.enchants.push_back({ 1, 1, 2, { } });
        }
    }

    return item;
}

// Builds one deterministic synthetic CharacterRecord with populated colors and skills.
CharacterRecord make_character(std::size_t index)
{
    CharacterRecord character;
    character.schema_version = 1;
    character.persistent_id = rots::domain_ids::PersistentId { 1000u + index };
    character.name = "Hero" + std::string(1, static_cast<char>('a' + (index / 26)))
        + std::string(1, static_cast<char>('a' + (index % 26)));
    character.title = "the Stalwart Adventurer of Arda";
    character.description
        = "A seasoned traveller wearing battle-worn mail and carrying a carved wooden staff.\n"
          "Their cloak is dusty from the roads of Eriador.";
    character.load_room = rots::domain_ids::RoomVnum { 3001 + static_cast<std::int32_t>(index) };
    character.race = 1 + static_cast<std::int32_t>(index % 8);
    character.level = 10 + static_cast<std::int32_t>(index % 40);
    character.last_logon = 1700000000 + static_cast<std::int64_t>(index * 600);
    character.birth = 1600000000 + static_cast<std::int64_t>(index * 3600);
    character.played_seconds = 100000 + static_cast<std::int32_t>(index * 7200);
    character.sex = 1 + static_cast<std::int32_t>(index % 2);
    character.bodytype = 0;
    character.language = 122;
    character.hometown = 100;
    character.weight = 18000;
    character.height = 178;
    character.alignment = -200 + static_cast<std::int32_t>(index * 15);
    character.mini_level = static_cast<std::int32_t>(index % 99);
    character.max_mini_level = character.mini_level;
    character.spells_to_learn = 4;
    character.rerolls = 1;
    character.wimp_level = 50;
    character.raw_perception = 85;
    character.perception = 85;
    character.tactics = 3;
    character.shooting = 2;
    character.casting = 2;
    character.two_handed = (index % 2 == 0);
    character.drunk = 0;
    character.full = 12;
    character.thirst = 10;

    character.temporary_abilities = { 18, 15, 16, 17, 16, 18, 280, 120, 150 };
    character.rolled_abilities = { 17, 15, 16, 16, 15, 17, 250, 110, 140 };
    character.points.bodypart_hit = { 25, 22, 24, 24, 20, 20, 28, 26, 23, 21, 19 };
    character.points.gold = 5000 + static_cast<std::int32_t>(index * 137);
    character.points.experience = 123456 + static_cast<std::int32_t>(index * 9999);
    character.points.spirit = 100;
    character.points.mana_regen = 5;
    character.points.health_regen = 8;
    character.points.move_regen = 10;
    character.points.offense = 110;
    character.points.damage = 28;
    character.points.energy_regen = 12;
    character.points.parry = 85;
    character.points.dodge = 60;
    character.points.encumbrance = 40;
    character.points.willpower = 55;
    character.points.spell_pen = 15;
    character.points.spell_power = 20;

    for (std::size_t prof_index = 0; prof_index < character.professions.size(); ++prof_index) {
        character.professions[prof_index] = {
            5 + static_cast<std::int32_t>((index + prof_index * 3) % 25),
            10 + static_cast<std::int32_t>(prof_index * 5),
            10 + static_cast<std::int32_t>(prof_index * 5),
            50000 + static_cast<std::int64_t>(prof_index * 12000),
        };
    }

    character.talks = { 45, 100, 30 };
    for (std::size_t skill_step = 0; skill_step < 45; ++skill_step) {
        character.skills[(skill_step * 3) % 120]
            = 35 + static_cast<std::int32_t>((skill_step + index) % 60);
    }

    character.player_flags = { "siteok", "loadroom" };
    character.preference_flags = { "brief", "compact", "prompt", "color", "advanced_prompt" };
    character.hide_flags = { };

    const std::array<std::string_view, 6> affect_flags = {
        "detect_hidden",
        "infrared",
        "sanctuary",
        "shield",
        "flying",
        "detect_invisible",
    };
    character.affected_flags.assign(affect_flags.begin(), affect_flags.end());
    for (std::size_t affect_index = 0; affect_index < affect_flags.size(); ++affect_index) {
        CharacterRecord::Affect affect;
        affect.type = 50 + static_cast<std::int32_t>(affect_index * 7);
        affect.duration = 12 + static_cast<std::int32_t>(affect_index * 4);
        affect.time_phase = static_cast<std::int32_t>(affect_index % 4);
        affect.modifier = static_cast<std::int32_t>(affect_index + 1);
        affect.location = 18 + static_cast<std::int32_t>(affect_index % 5);
        affect.counter = static_cast<std::int32_t>(affect_index);
        affect.effect_modifier = 0;
        affect.flags = { std::string(affect_flags[affect_index]) };
        character.affects.push_back(std::move(affect));
    }

    character.colors["narrate"] = { { "ansi16", 6, 0, 0, 0 }, { "default", 0, 0, 0, 0 } };
    character.colors["say"] = { { "truecolor", 11, 220, 200, 120 }, { "default", 0, 0, 0, 0 } };
    character.colors["hit"] = { { "ansi16", 1, 0, 0, 0 }, { "default", 0, 0, 0, 0 } };
    return character;
}

// Builds one deterministic synthetic InventoryBundleRecord with objects, followers, and aliases.
InventoryBundleRecord make_inventory(std::size_t index)
{
    InventoryBundleRecord bundle;
    bundle.schema_version = 2;
    bundle.saved_at = 1700000500 + static_cast<std::int64_t>(index * 300);
    bundle.rent_code = 1;
    bundle.net_cost_per_hour = 125;
    bundle.gold = 3500 + static_cast<std::int32_t>(index * 42);
    bundle.item_count = 35;
    bundle.spare = { 1, 0, 0, 0, 0, 0, 0, 0 };
    for (std::size_t board_index = 0; board_index < bundle.board_points.size(); ++board_index) {
        bundle.board_points[board_index]
            = static_cast<std::int32_t>((index * 10 + board_index) % 500);
    }

    bundle.objects.reserve(35);
    for (std::size_t object_index = 0; object_index < 35; ++object_index) {
        auto mode = EnchantmentMode::NONE;
        if (object_index % 3 == 0) {
            mode = EnchantmentMode::POPULATED;
        }

        ObjectRecord item = make_object(index * 100 + object_index, mode);
        bundle.objects.push_back(std::move(item));
    }

    bundle.followers.resize(2);
    for (std::size_t follower_index = 0; follower_index < bundle.followers.size();
        ++follower_index) {
        auto& follower = bundle.followers[follower_index];
        follower.prototype
            = rots::domain_ids::MobVnum { 4000 + static_cast<std::int32_t>(follower_index) };
        follower.mount = rots::domain_ids::MobVnum { 0 };
        follower.wimpy = 25;
        follower.experience = 10000 + static_cast<std::int32_t>(follower_index * 5000);
        follower.flag_config = static_cast<std::int32_t>(follower_index);
        follower.objects.reserve(8);
        for (std::size_t object_index = 0; object_index < 8; ++object_index) {
            auto mode = EnchantmentMode::NONE;
            if (object_index == 0) {
                mode = EnchantmentMode::POPULATED;
            }

            ObjectRecord carried_item
                = make_object(index * 100 + 50 + follower_index * 10 + object_index, mode);
            follower.objects.push_back(std::move(carried_item));
        }
    }

    bundle.aliases.reserve(25);
    for (std::size_t alias_index = 0; alias_index < 25; ++alias_index) {
        bundle.aliases.push_back({ "cmd" + std::to_string(alias_index),
            "cast 'magic missile' orc #" + std::to_string(alias_index + 1), { } });
    }

    return bundle;
}

// Inserts extension_fragment immediately before marker_key, aborting if marker_key is absent.
std::string inject_unknown_extension(
    std::string json, std::string_view marker_key, std::string_view extension_fragment)
{
    const auto pos = json.find(marker_key);
    if (pos == std::string::npos) {
        std::fprintf(stderr, "inject_unknown_extension: missing marker '%.*s'\n",
            static_cast<int>(marker_key.size()), marker_key.data());
        std::abort();
    }

    json.insert(pos, extension_fragment);
    return json;
}

// Lowercases ASCII uppercase letters in value.
std::string lowercase(std::string value)
{
    for (char& letter : value) {
        if (letter >= 'A' && letter <= 'Z') {
            letter = static_cast<char>(letter - 'A' + 'a');
        }
    }

    return value;
}

// Per-phase millisecond timing samples collected across one round of repo.save calls.
struct PhaseTimings {
    std::vector<double> index_load_ms; // Duration of index_update load_character calls.
    std::vector<double> save_character_ms; // Duration of PlayerFiles::save_character calls.
    std::vector<double> save_inventory_ms; // Duration of PlayerFiles::save_inventory calls.
    std::vector<double> commit_ms; // Duration of TransactionGuard::commit calls.
    std::vector<double> total_save_ms; // End-to-end duration of CharacterRepository::save calls.
};

// Wraps a TransactionGuard and records its commit duration.
class TimingTransactionGuard final : public TransactionGuard {
public:
    // Takes ownership of guard_result (must succeed) and writes commit duration to out_commit_ms.
    TimingTransactionGuard(
        StoreResult<std::unique_ptr<TransactionGuard>> guard_result, double& out_commit_ms)
        : owned_result(std::move(guard_result))
        , commit_ms(out_commit_ms)
    {
    }

    // Commits the wrapped transaction and records elapsed milliseconds.
    StoreStatus commit() override
    {
        const auto start = Clock::now();
        auto status = underlying().commit();
        commit_ms = to_ms(Clock::now() - start);
        return status;
    }

    // Aborts the wrapped transaction.
    void abort() noexcept override { underlying().abort(); }

    // Borrows the underlying TransactionGuard.
    TransactionGuard& underlying() { return **owned_result.value(); }

private:
    StoreResult<std::unique_ptr<TransactionGuard>> owned_result; // Owns inner transaction guard.
    double& commit_ms; // Destination slot for the most recent commit duration.
};

// Wraps a TransactionCoordinator to return TimingTransactionGuard instances.
class TimingCoordinator final : public TransactionCoordinator {
public:
    // Borrows wrapped, which must outlive this coordinator.
    explicit TimingCoordinator(TransactionCoordinator& wrapped)
        : inner(wrapped)
    {
    }

    // Begins a write transaction wrapped in TimingTransactionGuard.
    StoreResult<std::unique_ptr<TransactionGuard>> begin_write() override
    {
        auto result = inner.begin_write();
        if (!result) {
            return result;
        }

        return StoreResult<std::unique_ptr<TransactionGuard>>::success(
            std::make_unique<TimingTransactionGuard>(std::move(result), m_last_commit_ms));
    }

    // Resets the most recent commit duration sample.
    void reset_timings() noexcept { m_last_commit_ms = 0.0; }

    // Most recent commit duration in milliseconds.
    [[nodiscard]] double last_commit_ms() const noexcept { return m_last_commit_ms; }

private:
    TransactionCoordinator& inner; // Underlying coordinator performing real file commits.
    double m_last_commit_ms = 0.0; // Most recent commit duration in milliseconds.
};

// Wraps a CharacterStore to record load_character, save_character, and save_inventory timings.
class TimingCharacterStore final : public CharacterStore {
public:
    // Borrows wrapped, which must outlive this store adapter.
    explicit TimingCharacterStore(CharacterStore& wrapped)
        : inner(wrapped)
    {
    }

    // Loads one character and records elapsed milliseconds.
    StoreResult<CharacterRecord> load_character(CharacterKey key) const override
    {
        const auto start = Clock::now();
        auto result = inner.load_character(key);
        m_last_load_ms = to_ms(Clock::now() - start);
        return result;
    }

    // Delegates inventory loading directly to inner.
    StoreResult<InventoryBundleRecord> load_inventory(CharacterKey key) const override
    {
        return inner.load_inventory(key);
    }

    // Saves one character through the unwrapped guard and records elapsed milliseconds.
    StoreStatus save_character(TransactionGuard& batch, std::string_view owner_email,
        const CharacterRecord& character) override
    {
        auto& wrapped = static_cast<TimingTransactionGuard&>(batch);
        const auto start = Clock::now();
        auto status = inner.save_character(wrapped.underlying(), owner_email, character);
        m_last_save_char_ms = to_ms(Clock::now() - start);
        return status;
    }

    // Saves one inventory through the unwrapped guard and records elapsed milliseconds.
    StoreStatus save_inventory(
        TransactionGuard& batch, CharacterKey key, const InventoryBundleRecord& inventory) override
    {
        auto& wrapped = static_cast<TimingTransactionGuard&>(batch);
        const auto start = Clock::now();
        auto status = inner.save_inventory(wrapped.underlying(), key, inventory);
        m_last_save_inv_ms = to_ms(Clock::now() - start);
        return status;
    }

    // Delegates unsaved-character reservation directly to inner.
    StoreStatus reserve_unsaved(TransactionGuard& batch, CharacterKey key) override
    {
        auto& wrapped = static_cast<TimingTransactionGuard&>(batch);
        return inner.reserve_unsaved(wrapped.underlying(), key);
    }

    // Delegates character deletion directly to inner.
    StoreStatus delete_character(
        TransactionGuard& batch, CharacterKey key, Removal removal) override
    {
        auto& wrapped = static_cast<TimingTransactionGuard&>(batch);
        return inner.delete_character(wrapped.underlying(), key, removal);
    }

    // Delegates summary scanning directly to inner.
    StoreResult<std::vector<Summary>> scan_summaries() const override
    {
        return inner.scan_summaries();
    }

    // Resets all per-operation timing samples.
    void reset_timings() noexcept
    {
        m_last_load_ms = 0.0;
        m_last_save_char_ms = 0.0;
        m_last_save_inv_ms = 0.0;
    }

    // Most recent load_character duration in milliseconds.
    [[nodiscard]] double last_load_ms() const noexcept { return m_last_load_ms; }
    // Most recent save_character duration in milliseconds.
    [[nodiscard]] double last_save_char_ms() const noexcept { return m_last_save_char_ms; }
    // Most recent save_inventory duration in milliseconds.
    [[nodiscard]] double last_save_inv_ms() const noexcept { return m_last_save_inv_ms; }

private:
    CharacterStore& inner; // Underlying character store performing real codec and I/O work.
    mutable double m_last_load_ms = 0.0; // Most recent load_character duration in milliseconds.
    double m_last_save_char_ms = 0.0; // Most recent save_character duration in milliseconds.
    double m_last_save_inv_ms = 0.0; // Most recent save_inventory duration in milliseconds.
};

// Precomputed synthetic fixtures shared across codec and repository benchmarks.
struct Dataset {
    std::vector<std::string> emails; // Normalized owner email per account.
    std::vector<AccountRecord> accounts; // Synthetic accounts owning the characters.
    std::vector<CharacterRecord> fresh_chars; // Records without source_json.
    std::vector<InventoryBundleRecord> fresh_invs; // Inventories without source_json.
    std::vector<std::string> clean_char_json; // Canonical character JSON with colors populated.
    std::vector<std::string> empty_colors_char_json; // Base-layout JSON with "colors":{}.
    std::vector<std::string> clean_inv_json; // Canonical inventory JSON.
    std::vector<std::string> unknown_char_json; // Character JSON carrying unknown extensions.
    std::vector<std::string> unknown_inv_json; // Inventory JSON carrying unknown extensions.
    std::vector<CharacterRecord> clean_decoded_chars; // Decoded populated-color characters.
    std::vector<CharacterRecord> empty_colors_decoded_chars; // Decoded empty-color characters.
    std::vector<InventoryBundleRecord> clean_decoded_invs; // Decoded canonical inventories.
    std::vector<CharacterRecord> unknown_decoded_chars; // Decoded characters with extensions.
    std::vector<InventoryBundleRecord> unknown_decoded_invs; // Decoded inventories with extensions.
    std::size_t avg_char_bytes = 0; // Mean byte length of clean_char_json entries.
    std::size_t avg_inv_bytes = 0; // Mean byte length of clean_inv_json entries.
};

// Removes a temporary benchmark directory when leaving scope.
struct TempDirectoryCleanup {
    disk::path path; // Directory tree to remove recursively on destruction.

    // Deletes path, ignoring filesystem errors during teardown.
    ~TempDirectoryCleanup()
    {
        std::error_code ignored;
        disk::remove_all(path, ignored);
    }
};

// Generates the full synthetic dataset used by all codec and repository timing rows.
Dataset build_dataset()
{
    Dataset data;
    data.emails.reserve(ACCOUNT_COUNT);
    data.accounts.reserve(ACCOUNT_COUNT);
    for (std::size_t account_index = 0; account_index < ACCOUNT_COUNT; ++account_index) {
        AccountRecord account;
        account.account_name = "account" + std::to_string(account_index);
        account.normalized_email = "user" + std::to_string(account_index) + "@example.com";
        account.updated_at = 1700000000;
        data.emails.push_back(account.normalized_email);
        data.accounts.push_back(std::move(account));
    }

    std::size_t total_char_bytes = 0;
    std::size_t total_inv_bytes = 0;
    for (std::size_t index = 0; index < CHARACTER_COUNT; ++index) {
        auto character = make_character(index);
        auto empty_colors_character = character;
        empty_colors_character.colors.clear();
        auto inventory = make_inventory(index);
        const std::size_t account_index = index / CHARACTERS_PER_ACCOUNT;
        add_character_link(data.accounts[account_index], lowercase(character.name));

        auto encoded_char = encode_character(character);
        auto encoded_empty_char = encode_character(empty_colors_character);
        auto encoded_inv = encode_inventory(inventory);
        if (!encoded_char || !encoded_empty_char || !encoded_inv) {
            std::cerr << "Failed to build initial encoded fixture at index " << index << "\n";
            std::exit(1);
        }

        // Guarantee base-layout empty colors object is present (default new character).
        std::string empty_char_json = *encoded_empty_char.value();
        if (empty_char_json.find(R"("colors":{})") == std::string::npos) {
            const auto conditions_pos = empty_char_json.find(R"(,"conditions":)");
            if (conditions_pos == std::string::npos) {
                std::cerr << "Failed to find conditions marker for base empty-colors fixture\n";
                std::exit(1);
            }

            empty_char_json.insert(conditions_pos, R"(,"colors":{})");
        }

        total_char_bytes += encoded_char.value()->size();
        total_inv_bytes += encoded_inv.value()->size();

        auto unknown_char_json = inject_unknown_extension(
            *encoded_char.value(), R"("title":)", R"("future_char_ext":{"k":[1,2,3]},)");
        unknown_char_json = inject_unknown_extension(
            std::move(unknown_char_json), R"("modifier":)", R"("future_aff_ext":42,)");
        auto unknown_inv_json = inject_unknown_extension(
            *encoded_inv.value(), R"("rent":)", R"("future_inv_ext":{"note":"keep"},)");
        unknown_inv_json = inject_unknown_extension(
            std::move(unknown_inv_json), R"("timer":)", R"("future_obj_ext":"v1",)");

        auto decoded_clean_char = decode_character(*encoded_char.value());
        auto decoded_empty_char = decode_character(empty_char_json);
        auto decoded_clean_inv = decode_inventory(*encoded_inv.value());
        auto decoded_unknown_char = decode_character(unknown_char_json);
        auto decoded_unknown_inv = decode_inventory(unknown_inv_json);
        if (!decoded_clean_char || !decoded_empty_char || !decoded_clean_inv
            || !decoded_unknown_char || !decoded_unknown_inv) {
            std::cerr << "Failed to decode fixture at index " << index << "\n";
            std::exit(1);
        }

        data.fresh_chars.push_back(std::move(character));
        data.fresh_invs.push_back(std::move(inventory));
        data.clean_char_json.push_back(std::move(*encoded_char.value()));
        data.empty_colors_char_json.push_back(std::move(empty_char_json));
        data.clean_inv_json.push_back(std::move(*encoded_inv.value()));
        data.unknown_char_json.push_back(std::move(unknown_char_json));
        data.unknown_inv_json.push_back(std::move(unknown_inv_json));
        data.clean_decoded_chars.push_back(std::move(*decoded_clean_char.value()));
        data.empty_colors_decoded_chars.push_back(std::move(*decoded_empty_char.value()));
        data.clean_decoded_invs.push_back(std::move(*decoded_clean_inv.value()));
        data.unknown_decoded_chars.push_back(std::move(*decoded_unknown_char.value()));
        data.unknown_decoded_invs.push_back(std::move(*decoded_unknown_inv.value()));
    }

    data.avg_char_bytes = total_char_bytes / CHARACTER_COUNT;
    data.avg_inv_bytes = total_inv_bytes / CHARACTER_COUNT;
    return data;
}

// Runs measure once per character index and returns timing statistics for the round.
template <class MeasureFn>
TimingStats measure_round(MeasureFn&& measure)
{
    std::vector<double> per_char;
    per_char.reserve(CHARACTER_COUNT);
    for (std::size_t index = 0; index < CHARACTER_COUNT; ++index) {
        const auto start = Clock::now();
        measure(index);
        per_char.push_back(to_ms(Clock::now() - start));
    }

    return summarize(per_char);
}

// Runs one warmup round plus BENCHMARK_ROUNDS measured rounds and returns component medians.
template <class MeasureFn>
TimingStats measure_median(MeasureFn&& measure)
{
    (void)measure_round(measure);
    std::vector<TimingStats> rounds;
    rounds.reserve(BENCHMARK_ROUNDS);
    for (std::size_t round = 0; round < BENCHMARK_ROUNDS; ++round) {
        rounds.push_back(measure_round(measure));
    }

    return median_stats(rounds);
}

// Runs one warmup round plus BENCHMARK_ROUNDS measured repo.save rounds and prints phase rows.
// Returns false, after printing the label and index, when a save fails.
bool measure_repo_saves(std::string_view label, const std::vector<std::string>& emails,
    CharacterRepository& repo, TimingCharacterStore& timed_chars, TimingCoordinator& coordinator,
    std::vector<CharacterRecord>& in_out_chars, std::vector<InventoryBundleRecord>& in_out_invs)
{
    std::vector<TimingStats> total_rounds;
    std::vector<TimingStats> index_rounds;
    std::vector<TimingStats> save_char_rounds;
    std::vector<TimingStats> save_inv_rounds;
    std::vector<TimingStats> commit_rounds;
    for (std::size_t round = 0; round <= BENCHMARK_ROUNDS; ++round) {
        PhaseTimings phase;
        for (std::size_t index = 0; index < CHARACTER_COUNT; ++index) {
            in_out_chars[index].points.gold += 1;
            in_out_invs[index].gold += 1;
            const auto& email = emails[index / CHARACTERS_PER_ACCOUNT];
            const CharacterKey key { email, in_out_chars[index].name };

            timed_chars.reset_timings();
            coordinator.reset_timings();

            const auto start = Clock::now();
            const auto status = repo.save(key, in_out_chars[index], &in_out_invs[index]);
            const double elapsed = to_ms(Clock::now() - start);
            if (!status) {
                std::cerr << label << " failed at index=" << index << "\n";
                return false;
            }

            phase.total_save_ms.push_back(elapsed);
            phase.index_load_ms.push_back(timed_chars.last_load_ms());
            phase.save_character_ms.push_back(timed_chars.last_save_char_ms());
            phase.save_inventory_ms.push_back(timed_chars.last_save_inv_ms());
            phase.commit_ms.push_back(coordinator.last_commit_ms());
        }

        if (round > 0) {
            total_rounds.push_back(summarize(phase.total_save_ms));
            index_rounds.push_back(summarize(phase.index_load_ms));
            save_char_rounds.push_back(summarize(phase.save_character_ms));
            save_inv_rounds.push_back(summarize(phase.save_inventory_ms));
            commit_rounds.push_back(summarize(phase.commit_ms));
        }
    }

    const TimingStats total_median = median_stats(total_rounds);
    const TimingStats index_median = median_stats(index_rounds);
    const TimingStats save_char_median = median_stats(save_char_rounds);
    const TimingStats save_inv_median = median_stats(save_inv_rounds);
    const TimingStats commit_median = median_stats(commit_rounds);
    print_row(label, total_median);
    print_row("  - index_update load_character", index_median);
    print_row("  - PlayerFiles::save_character", save_char_median);
    print_row("  - PlayerFiles::save_inventory", save_inv_median);
    print_row("  - TransactionGuard::commit", commit_median);
    return true;
}

} // namespace

int main()
{
    const Dataset data = build_dataset();
    // Volatile sink prevents dead-code elimination from optimizing away measured codec calls.
    volatile std::size_t sink = 0;

    std::cout << "Persistence benchmark (" << CHARACTER_COUNT << " chars, " << BENCHMARK_ROUNDS
              << " rounds median, sizeof(void*)=" << sizeof(void*) << ")\n";
    std::cout << "Avg JSON size: character=" << data.avg_char_bytes
              << " bytes, inventory=" << data.avg_inv_bytes << " bytes\n\n";

    std::cout << "--- Codec Decode ---\n";
    const TimingStats decode_char_clean = measure_median([&](std::size_t index) -> void {
        const auto result = decode_character(data.clean_char_json[index]);
        if (!result) {
            std::cerr << "decode_character (clean) failed at index=" << index << "\n";
            std::exit(2);
        }

        sink += result.value()->level;
    });
    print_row("decode_character (clean)", decode_char_clean);
    const TimingStats decode_char_empty = measure_median([&](std::size_t index) -> void {
        const auto result = decode_character(data.empty_colors_char_json[index]);
        if (!result) {
            std::cerr << "decode_character (empty colors) failed at index=" << index << "\n";
            std::exit(2);
        }

        sink += result.value()->level;
    });
    print_row("decode_character (empty colors)", decode_char_empty);
    const TimingStats decode_char_unknown = measure_median([&](std::size_t index) -> void {
        const auto result = decode_character(data.unknown_char_json[index]);
        if (!result) {
            std::cerr << "decode_character (unknown ext) failed at index=" << index << "\n";
            std::exit(2);
        }

        sink += result.value()->level;
    });
    print_row("decode_character (unknown ext)", decode_char_unknown);
    const TimingStats decode_inv_clean = measure_median([&](std::size_t index) -> void {
        const auto result = decode_inventory(data.clean_inv_json[index]);
        if (!result) {
            std::cerr << "decode_inventory (clean) failed at index=" << index << "\n";
            std::exit(2);
        }

        sink += result.value()->objects.size();
    });
    print_row("decode_inventory (clean)", decode_inv_clean);
    const TimingStats decode_inv_unknown = measure_median([&](std::size_t index) -> void {
        const auto result = decode_inventory(data.unknown_inv_json[index]);
        if (!result) {
            std::cerr << "decode_inventory (unknown ext) failed at index=" << index << "\n";
            std::exit(2);
        }

        sink += result.value()->objects.size();
    });
    print_row("decode_inventory (unknown ext)", decode_inv_unknown);

    std::cout << "\n--- Codec Encode ---\n";
    const TimingStats encode_char_empty = measure_median([&](std::size_t index) -> void {
        const auto result = encode_character(data.fresh_chars[index]);
        if (!result) {
            std::cerr << "encode_character (empty source) failed at index=" << index << "\n";
            std::exit(3);
        }

        sink += result.value()->size();
    });
    print_row("encode_character (empty source)", encode_char_empty);
    const TimingStats encode_char_unchanged = measure_median([&](std::size_t index) -> void {
        const auto result = encode_character(data.clean_decoded_chars[index]);
        if (!result) {
            std::cerr << "encode_character (clean, unchanged) failed at index=" << index << "\n";
            std::exit(3);
        }

        sink += result.value()->size();
    });
    print_row("encode_character (clean, unchanged)", encode_char_unchanged);
    const TimingStats encode_char_edit = measure_median([&](std::size_t index) -> void {
        auto copy = data.clean_decoded_chars[index];
        copy.points.gold += 1;
        const auto result = encode_character(copy);
        if (!result) {
            std::cerr << "encode_character (clean, 1-field edit) failed at index=" << index << "\n";
            std::exit(3);
        }

        sink += result.value()->size();
    });
    print_row("encode_character (clean, 1-field edit)", encode_char_edit);
    const TimingStats encode_char_empty_colors_edit
        = measure_median([&](std::size_t index) -> void {
              auto copy = data.empty_colors_decoded_chars[index];
              copy.points.gold += 1;
              const auto result = encode_character(copy);
              if (!result) {
                  std::cerr << "encode_character (empty colors, 1-edit) failed at index=" << index
                            << "\n";
                  std::exit(3);
              }

              sink += result.value()->size();
          });
    print_row("encode_character (empty colors, 1-edit)", encode_char_empty_colors_edit);
    const TimingStats encode_char_unknown_edit = measure_median([&](std::size_t index) -> void {
        auto copy = data.unknown_decoded_chars[index];
        copy.points.gold += 1;
        const auto result = encode_character(copy);
        if (!result) {
            std::cerr << "encode_character (unknown, 1-field edit) failed at index=" << index
                      << "\n";
            std::exit(3);
        }

        sink += result.value()->size();
    });
    print_row("encode_character (unknown, 1-field edit)", encode_char_unknown_edit);

    const TimingStats encode_inv_empty = measure_median([&](std::size_t index) -> void {
        const auto result = encode_inventory(data.fresh_invs[index]);
        if (!result) {
            std::cerr << "encode_inventory (empty source) failed at index=" << index << "\n";
            std::exit(3);
        }

        sink += result.value()->size();
    });
    print_row("encode_inventory (empty source)", encode_inv_empty);
    const TimingStats encode_inv_unchanged = measure_median([&](std::size_t index) -> void {
        const auto result = encode_inventory(data.clean_decoded_invs[index]);
        if (!result) {
            std::cerr << "encode_inventory (clean, unchanged) failed at index=" << index << "\n";
            std::exit(3);
        }

        sink += result.value()->size();
    });
    print_row("encode_inventory (clean, unchanged)", encode_inv_unchanged);
    const TimingStats encode_inv_edit = measure_median([&](std::size_t index) -> void {
        auto copy = data.clean_decoded_invs[index];
        copy.gold += 1;
        const auto result = encode_inventory(copy);
        if (!result) {
            std::cerr << "encode_inventory (clean, 1-field edit) failed at index=" << index << "\n";
            std::exit(3);
        }

        sink += result.value()->size();
    });
    print_row("encode_inventory (clean, 1-field edit)", encode_inv_edit);
    const TimingStats encode_inv_unknown_edit = measure_median([&](std::size_t index) -> void {
        auto copy = data.unknown_decoded_invs[index];
        copy.gold += 1;
        const auto result = encode_inventory(copy);
        if (!result) {
            std::cerr << "encode_inventory (unknown, 1-field edit) failed at index=" << index
                      << "\n";
            std::exit(3);
        }

        sink += result.value()->size();
    });
    print_row("encode_inventory (unknown, 1-field edit)", encode_inv_unknown_edit);

    std::error_code error;
    const auto timestamp_ticks = Clock::now().time_since_epoch().count();
    const disk::path temp_root
        = disk::temp_directory_path(error) / ("rots-perf-bench-" + std::to_string(timestamp_ticks));
    if (error || !disk::create_directories(temp_root, error)) {
        std::cerr << "Failed to create temp dir: " << error.message() << "\n";
        return 4;
    }

    TempDirectoryCleanup cleanup { temp_root };
    SilentLogger logger;
    EmptyCatalog catalog;
    AtomicFileStore files(temp_root, logger);
    PlayerFiles player_files(files);
    TimingCoordinator coordinator(files);
    TimingCharacterStore timed_chars(player_files);

    CharacterRepository repo(
        { player_files, timed_chars, player_files, player_files, coordinator }, catalog, logger);

    {
        auto guard = files.begin_write();
        if (!guard) {
            std::cerr << "Initial seed begin_write failed\n";
            return 5;
        }

        for (const auto& account : data.accounts) {
            if (!player_files.save(**guard.value(), account)) {
                std::cerr << "Initial seed save_account failed\n";
                return 5;
            }
        }

        for (std::size_t index = 0; index < CHARACTER_COUNT; ++index) {
            const auto& email = data.emails[index / CHARACTERS_PER_ACCOUNT];
            const CharacterRecord* character_ptr = &data.clean_decoded_chars[index];
            const InventoryBundleRecord* inventory_ptr = &data.clean_decoded_invs[index];
            if (index >= MIXED_CLEAN_COUNT) {
                character_ptr = &data.unknown_decoded_chars[index];
                inventory_ptr = &data.unknown_decoded_invs[index];
            }

            if (!player_files.save_character(**guard.value(), email, *character_ptr)
                || !player_files.save_inventory(
                    **guard.value(), { email, character_ptr->name }, *inventory_ptr)) {
                std::cerr << "Initial seed save_character/inventory failed at index=" << index
                          << "\n";
                return 5;
            }
        }

        if (!(*guard.value())->commit()) {
            std::cerr << "Initial seed commit failed\n";
            return 5;
        }
    }

    if (!repo.rebuild_index()) {
        std::cerr << "rebuild_index failed\n";
        return 6;
    }

    std::cout << "\n--- CharacterRepository (AtomicFileStore under temp_directory_path) ---\n";
    const std::string login_label
        = "load_for_login (" + std::to_string(CHARACTER_COUNT) + " chars)";
    const TimingStats login_stats = measure_median([&](std::size_t index) -> void {
        const auto& email = data.emails[index / CHARACTERS_PER_ACCOUNT];
        const auto& name = data.clean_decoded_chars[index].name;
        const auto result = repo.load_for_login({ email, name });
        if (!result) {
            std::cerr << "load_for_login failed at index=" << index << "\n";
            std::exit(7);
        }

        sink += result.value()->character.level;
    });
    print_row(login_label, login_stats);

    auto mixed_chars = data.clean_decoded_chars;
    auto mixed_invs = data.clean_decoded_invs;
    for (std::size_t index = MIXED_CLEAN_COUNT; index < CHARACTER_COUNT; ++index) {
        mixed_chars[index] = data.unknown_decoded_chars[index];
        mixed_invs[index] = data.unknown_decoded_invs[index];
    }

    const std::string mixed_label = "repo.save total (" + std::to_string(MIXED_CLEAN_COUNT)
        + " clean + " + std::to_string(MIXED_UNKNOWN_COUNT) + " unk)";
    if (!measure_repo_saves(
            mixed_label, data.emails, repo, timed_chars, coordinator, mixed_chars, mixed_invs)) {
        return 8;
    }

    auto clean_chars = data.clean_decoded_chars;
    auto clean_invs = data.clean_decoded_invs;
    for (std::size_t index = MIXED_CLEAN_COUNT; index < CHARACTER_COUNT; ++index) {
        const auto& email = data.emails[index / CHARACTERS_PER_ACCOUNT];
        auto guard = files.begin_write();
        if (!guard || !player_files.save_character(**guard.value(), email, clean_chars[index])
            || !player_files.save_inventory(
                **guard.value(), { email, clean_chars[index].name }, clean_invs[index])
            || !(*guard.value())->commit()) {
            std::cerr << "Failed to reseed clean record at index=" << index << "\n";
            return 9;
        }
    }

    const std::string clean_label
        = "repo.save total (" + std::to_string(CHARACTER_COUNT) + " clean)";
    if (!measure_repo_saves(
            clean_label, data.emails, repo, timed_chars, coordinator, clean_chars, clean_invs)) {
        return 10;
    }

    auto empty_colors_chars = data.empty_colors_decoded_chars;
    auto empty_colors_invs = data.clean_decoded_invs;
    for (std::size_t index = 0; index < CHARACTER_COUNT; ++index) {
        const auto& email = data.emails[index / CHARACTERS_PER_ACCOUNT];
        auto guard = files.begin_write();
        if (!guard
            || !player_files.save_character(**guard.value(), email, empty_colors_chars[index])
            || !player_files.save_inventory(**guard.value(),
                { email, empty_colors_chars[index].name }, empty_colors_invs[index])
            || !(*guard.value())->commit()) {
            std::cerr << "Failed to reseed empty-colors record at index=" << index << "\n";
            return 11;
        }
    }

    const std::string empty_colors_label
        = "repo.save total (" + std::to_string(CHARACTER_COUNT) + " empty colors)";
    if (!measure_repo_saves(empty_colors_label, data.emails, repo, timed_chars, coordinator,
            empty_colors_chars, empty_colors_invs)) {
        return 12;
    }

    if (sink == 0) {
        std::cerr << "Benchmark sink was unexpectedly zero\n";
        return 1;
    }

    return 0;
}
