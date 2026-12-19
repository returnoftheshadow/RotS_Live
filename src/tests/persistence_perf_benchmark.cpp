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
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <numeric>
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
constexpr std::size_t BENCHMARK_ROUNDS = 5;

class SilentLogger final : public rots::diagnostic_log::DiagnosticLogger {
public:
    void log(rots::diagnostic_log::Severity, std::string_view) noexcept override { }
};

class EmptyCatalog final : public rots::world_catalog::PrototypeCatalog {
public:
    const WorldObjDef* find_object(rots::domain_ids::ObjVnum) const override { return nullptr; }
    const WorldMobDef* find_mobile(rots::domain_ids::MobVnum) const override { return nullptr; }
    rots::domain_ids::RoomRnum resolve_load_room(rots::domain_ids::RoomVnum) const override
    {
        return rots::domain_ids::RoomRnum { -1 };
    }
};

struct TimingStats {
    double total_ms = 0.0;
    double avg_ms = 0.0;
    double max_ms = 0.0;
};

double to_ms(Clock::duration duration)
{
    return std::chrono::duration<double, std::milli>(duration).count();
}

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

double median(std::vector<double> values)
{
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const std::size_t mid = values.size() / 2;
    if (values.size() % 2 == 1) {
        return values[mid];
    }
    return 0.5 * (values[mid - 1] + values[mid]);
}

TimingStats median_stats(const std::vector<TimingStats>& rounds)
{
    std::vector<double> totals;
    std::vector<double> avgs;
    std::vector<double> maxes;
    totals.reserve(rounds.size());
    avgs.reserve(rounds.size());
    maxes.reserve(rounds.size());
    for (const auto& round : rounds) {
        totals.push_back(round.total_ms);
        avgs.push_back(round.avg_ms);
        maxes.push_back(round.max_ms);
    }
    return { median(std::move(totals)), median(std::move(avgs)), median(std::move(maxes)) };
}

void print_row(std::string_view label, const TimingStats& stats)
{
    std::cout << std::left << std::setw(42) << label
              << " total=" << std::fixed << std::setprecision(2) << std::setw(8) << stats.total_ms
              << " ms  avg=" << std::setprecision(3) << std::setw(7) << stats.avg_ms
              << " ms  max=" << std::setprecision(3) << std::setw(7) << stats.max_ms << " ms\n";
}

void add_character_link(AccountRecord& out_account, const std::string& lower_name)
{
    out_account.characters.push_back(lower_name);
    AccountRecord::Link& link = out_account.character_links.emplace_back();
    link.character_name = lower_name;
    link.character_path = lower_name + ".character.json";
    link.object_path = lower_name + ".objects.json";
    link.exploits_path = lower_name + ".exploits.json";
}

ObjectRecord make_object(std::size_t seed, bool enchanted)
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
    item.extra_flags = (1u << 6) | (1u << 10) | ((seed % 5 == 0) ? (1u << 31) : 0u);
    item.bitvector = (seed % 3 == 0) ? ((1u << 1) | (1u << 12)) : 0u;
    item.weight = 150 + static_cast<std::int32_t>((seed * 37) % 800);
    item.timer = (seed % 4 == 0) ? -1 : static_cast<std::int32_t>(seed % 200);
    item.wear_position = static_cast<std::int32_t>(seed % 23);
    item.loaded_by = rots::domain_ids::PersistentId { 0u };
    item.version = static_cast<std::int32_t>(1 + (seed % 5));
    item.affects[0] = { 18, 2 + static_cast<std::int32_t>(seed % 5), { } };
    item.affects[1] = { 19, 1 + static_cast<std::int32_t>(seed % 3), { } };
    if (enchanted) {
        item.enchants.push_back({ 1, static_cast<std::int32_t>(seed % 3), 4, { } });
        if (seed % 2 == 0) {
            item.enchants.push_back({ 1, 1, 2, { } });
        }
    }
    return item;
}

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

    for (std::size_t p = 0; p < character.professions.size(); ++p) {
        character.professions[p] = {
            5 + static_cast<std::int32_t>((index + p * 3) % 25),
            10 + static_cast<std::int32_t>(p * 5),
            10 + static_cast<std::int32_t>(p * 5),
            50000 + static_cast<std::int64_t>(p * 12000),
        };
    }

    character.talks = { 45, 100, 30 };
    for (std::size_t s = 0; s < 45; ++s) {
        character.skills[(s * 3) % 120] = 35 + static_cast<std::int32_t>((s + index) % 60);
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
    for (std::size_t a = 0; a < affect_flags.size(); ++a) {
        CharacterRecord::Affect affect;
        affect.type = 50 + static_cast<std::int32_t>(a * 7);
        affect.duration = 12 + static_cast<std::int32_t>(a * 4);
        affect.time_phase = static_cast<std::int32_t>(a % 4);
        affect.modifier = static_cast<std::int32_t>(a + 1);
        affect.location = 18 + static_cast<std::int32_t>(a % 5);
        affect.counter = static_cast<std::int32_t>(a);
        affect.effect_modifier = 0;
        affect.flags = { std::string(affect_flags[a]) };
        character.affects.push_back(std::move(affect));
    }

    character.colors["narrate"] = { { "ansi16", 6, 0, 0, 0 }, { "default", 0, 0, 0, 0 } };
    character.colors["say"] = { { "truecolor", 11, 220, 200, 120 }, { "default", 0, 0, 0, 0 } };
    character.colors["hit"] = { { "ansi16", 1, 0, 0, 0 }, { "default", 0, 0, 0, 0 } };
    return character;
}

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
    for (std::size_t b = 0; b < bundle.board_points.size(); ++b) {
        bundle.board_points[b] = static_cast<std::int32_t>((index * 10 + b) % 500);
    }

    bundle.objects.reserve(35);
    for (std::size_t o = 0; o < 35; ++o) {
        bundle.objects.push_back(make_object(index * 100 + o, (o % 3 == 0)));
    }

    bundle.followers.resize(2);
    for (std::size_t f = 0; f < bundle.followers.size(); ++f) {
        auto& follower = bundle.followers[f];
        follower.prototype = rots::domain_ids::MobVnum { 4000 + static_cast<std::int32_t>(f) };
        follower.mount = rots::domain_ids::MobVnum { 0 };
        follower.wimpy = 25;
        follower.experience = 10000 + static_cast<std::int32_t>(f * 5000);
        follower.flag_config = static_cast<std::int32_t>(f);
        follower.objects.reserve(8);
        for (std::size_t o = 0; o < 8; ++o) {
            follower.objects.push_back(make_object(index * 100 + 50 + f * 10 + o, (o == 0)));
        }
    }

    bundle.aliases.reserve(25);
    for (std::size_t a = 0; a < 25; ++a) {
        bundle.aliases.push_back(
            { "cmd" + std::to_string(a), "cast 'magic missile' orc #" + std::to_string(a + 1), { } });
    }
    return bundle;
}

std::string inject_unknown_extension(std::string json, std::string_view marker_key,
    std::string_view extension_fragment)
{
    const auto pos = json.find(marker_key);
    if (pos != std::string::npos) {
        json.insert(pos, extension_fragment);
    }
    return json;
}

std::string lowercase(std::string value)
{
    for (char& ch : value) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return value;
}

struct PhaseTimings {
    std::vector<double> index_load_ms;
    std::vector<double> save_character_ms;
    std::vector<double> save_inventory_ms;
    std::vector<double> commit_ms;
    std::vector<double> total_save_ms;
};

class TimingTransactionGuard final : public TransactionGuard {
public:
    TimingTransactionGuard(std::unique_ptr<TransactionGuard> wrapped, double& out_commit_ms)
        : inner(std::move(wrapped))
        , commit_ms(out_commit_ms)
    {
    }

    StoreStatus commit() override
    {
        const auto start = Clock::now();
        auto status = inner->commit();
        commit_ms = to_ms(Clock::now() - start);
        return status;
    }

    void abort() noexcept override { inner->abort(); }

    TransactionGuard& underlying() { return *inner; }

private:
    std::unique_ptr<TransactionGuard> inner;
    double& commit_ms;
};

class TimingCoordinator final : public TransactionCoordinator {
public:
    explicit TimingCoordinator(TransactionCoordinator& wrapped)
        : inner(wrapped)
    {
    }

    StoreResult<std::unique_ptr<TransactionGuard>> begin_write() override
    {
        auto result = inner.begin_write();
        if (!result) {
            return result;
        }
        auto* guard_ptr = const_cast<std::unique_ptr<TransactionGuard>*>(result.value());
        return StoreResult<std::unique_ptr<TransactionGuard>>::success(
            std::make_unique<TimingTransactionGuard>(std::move(*guard_ptr), last_commit_ms));
    }

    double last_commit_ms = 0.0;

private:
    TransactionCoordinator& inner;
};

class TimingCharacterStore final : public CharacterStore {
public:
    explicit TimingCharacterStore(CharacterStore& wrapped)
        : inner(wrapped)
    {
    }

    StoreResult<CharacterRecord> load_character(CharacterKey key) const override
    {
        const auto start = Clock::now();
        auto result = inner.load_character(key);
        last_load_ms = to_ms(Clock::now() - start);
        return result;
    }

    StoreResult<InventoryBundleRecord> load_inventory(CharacterKey key) const override
    {
        return inner.load_inventory(key);
    }

    StoreStatus save_character(
        TransactionGuard& batch, std::string_view owner_email, const CharacterRecord& ch) override
    {
        auto& wrapped = static_cast<TimingTransactionGuard&>(batch);
        const auto start = Clock::now();
        auto status = inner.save_character(wrapped.underlying(), owner_email, ch);
        last_save_char_ms = to_ms(Clock::now() - start);
        return status;
    }

    StoreStatus save_inventory(TransactionGuard& batch, CharacterKey key,
        const InventoryBundleRecord& inv) override
    {
        auto& wrapped = static_cast<TimingTransactionGuard&>(batch);
        const auto start = Clock::now();
        auto status = inner.save_inventory(wrapped.underlying(), key, inv);
        last_save_inv_ms = to_ms(Clock::now() - start);
        return status;
    }

    StoreStatus reserve_unsaved(TransactionGuard& batch, CharacterKey key) override
    {
        auto& wrapped = static_cast<TimingTransactionGuard&>(batch);
        return inner.reserve_unsaved(wrapped.underlying(), key);
    }

    StoreStatus delete_character(
        TransactionGuard& batch, CharacterKey key, Removal removal) override
    {
        auto& wrapped = static_cast<TimingTransactionGuard&>(batch);
        return inner.delete_character(wrapped.underlying(), key, removal);
    }

    StoreResult<std::vector<Summary>> scan_summaries() const override
    {
        return inner.scan_summaries();
    }

    mutable double last_load_ms = 0.0;
    double last_save_char_ms = 0.0;
    double last_save_inv_ms = 0.0;

private:
    CharacterStore& inner;
};

struct Dataset {
    std::vector<std::string> emails;
    std::vector<AccountRecord> accounts;
    std::vector<CharacterRecord> fresh_chars;
    std::vector<InventoryBundleRecord> fresh_invs;
    std::vector<std::string> clean_char_json;
    std::vector<std::string> clean_inv_json;
    std::vector<std::string> unknown_char_json;
    std::vector<std::string> unknown_inv_json;
    std::vector<CharacterRecord> clean_decoded_chars;
    std::vector<InventoryBundleRecord> clean_decoded_invs;
    std::vector<CharacterRecord> unknown_decoded_chars;
    std::vector<InventoryBundleRecord> unknown_decoded_invs;
    std::size_t avg_char_bytes = 0;
    std::size_t avg_inv_bytes = 0;
};

Dataset build_dataset()
{
    Dataset data;
    data.emails.reserve(ACCOUNT_COUNT);
    data.accounts.reserve(ACCOUNT_COUNT);
    for (std::size_t a = 0; a < ACCOUNT_COUNT; ++a) {
        AccountRecord account;
        account.account_name = "account" + std::to_string(a);
        account.normalized_email = "user" + std::to_string(a) + "@example.com";
        account.updated_at = 1700000000;
        data.emails.push_back(account.normalized_email);
        data.accounts.push_back(std::move(account));
    }

    std::size_t total_char_bytes = 0;
    std::size_t total_inv_bytes = 0;
    for (std::size_t i = 0; i < CHARACTER_COUNT; ++i) {
        auto ch = make_character(i);
        auto inv = make_inventory(i);
        const std::size_t acct = i / CHARACTERS_PER_ACCOUNT;
        add_character_link(data.accounts[acct], lowercase(ch.name));

        auto enc_ch = encode_character(ch);
        auto enc_inv = encode_inventory(inv);
        if (!enc_ch || !enc_inv) {
            std::cerr << "Failed to build initial encoded fixture at index " << i << "\n";
            std::exit(1);
        }

        total_char_bytes += enc_ch.value()->size();
        total_inv_bytes += enc_inv.value()->size();

        auto unk_ch_json = inject_unknown_extension(
            *enc_ch.value(), R"("title":)", R"("future_char_ext":{"k":[1,2,3]},)");
        unk_ch_json = inject_unknown_extension(
            std::move(unk_ch_json), R"("modifier":)", R"("future_aff_ext":42,)");
        auto unk_inv_json = inject_unknown_extension(
            *enc_inv.value(), R"("rent":)", R"("future_inv_ext":{"note":"keep"},)");
        unk_inv_json = inject_unknown_extension(
            std::move(unk_inv_json), R"("timer":)", R"("future_obj_ext":"v1",)");

        auto dec_clean_ch = decode_character(*enc_ch.value());
        auto dec_clean_inv = decode_inventory(*enc_inv.value());
        auto dec_unk_ch = decode_character(unk_ch_json);
        auto dec_unk_inv = decode_inventory(unk_inv_json);
        if (!dec_clean_ch || !dec_clean_inv || !dec_unk_ch || !dec_unk_inv) {
            std::cerr << "Failed to decode fixture at index " << i << "\n";
            std::exit(1);
        }

        data.fresh_chars.push_back(std::move(ch));
        data.fresh_invs.push_back(std::move(inv));
        data.clean_char_json.push_back(std::move(*enc_ch.value()));
        data.clean_inv_json.push_back(std::move(*enc_inv.value()));
        data.unknown_char_json.push_back(std::move(unk_ch_json));
        data.unknown_inv_json.push_back(std::move(unk_inv_json));
        data.clean_decoded_chars.push_back(std::move(*dec_clean_ch.value()));
        data.clean_decoded_invs.push_back(std::move(*dec_clean_inv.value()));
        data.unknown_decoded_chars.push_back(std::move(*dec_unk_ch.value()));
        data.unknown_decoded_invs.push_back(std::move(*dec_unk_inv.value()));
    }

    data.avg_char_bytes = total_char_bytes / CHARACTER_COUNT;
    data.avg_inv_bytes = total_inv_bytes / CHARACTER_COUNT;
    return data;
}

template <class Fn>
TimingStats measure_round(Fn&& fn)
{
    std::vector<double> per_char;
    per_char.reserve(CHARACTER_COUNT);
    for (std::size_t i = 0; i < CHARACTER_COUNT; ++i) {
        const auto start = Clock::now();
        fn(i);
        per_char.push_back(to_ms(Clock::now() - start));
    }
    return summarize(per_char);
}

template <class Fn>
TimingStats measure_median(Fn&& fn)
{
    // Warmup pass.
    (void)measure_round(fn);
    std::vector<TimingStats> rounds;
    rounds.reserve(BENCHMARK_ROUNDS);
    for (std::size_t r = 0; r < BENCHMARK_ROUNDS; ++r) {
        rounds.push_back(measure_round(fn));
    }
    return median_stats(rounds);
}

} // namespace

int main()
{
    const Dataset data = build_dataset();
    volatile std::size_t sink = 0;

    std::cout << "Persistence 32-bit unoptimized benchmark (" << CHARACTER_COUNT
              << " chars, " << BENCHMARK_ROUNDS << " rounds median, sizeof(void*)="
              << sizeof(void*) << ")\n";
    std::cout << "Avg JSON size: character=" << data.avg_char_bytes
              << " bytes, inventory=" << data.avg_inv_bytes << " bytes\n\n";

    std::cout << "--- Codec Decode ---\n";
    print_row("decode_character (clean)", measure_median([&](std::size_t i) {
        auto r = decode_character(data.clean_char_json[i]);
        if (!r) {
            std::exit(2);
        }
        sink += r.value()->level;
    }));
    print_row("decode_character (unknown ext)", measure_median([&](std::size_t i) {
        auto r = decode_character(data.unknown_char_json[i]);
        if (!r) {
            std::exit(2);
        }
        sink += r.value()->level;
    }));
    print_row("decode_inventory (clean)", measure_median([&](std::size_t i) {
        auto r = decode_inventory(data.clean_inv_json[i]);
        if (!r) {
            std::exit(2);
        }
        sink += r.value()->objects.size();
    }));
    print_row("decode_inventory (unknown ext)", measure_median([&](std::size_t i) {
        auto r = decode_inventory(data.unknown_inv_json[i]);
        if (!r) {
            std::exit(2);
        }
        sink += r.value()->objects.size();
    }));

    std::cout << "\n--- Codec Encode ---\n";
    print_row("encode_character (empty source)", measure_median([&](std::size_t i) {
        auto r = encode_character(data.fresh_chars[i]);
        if (!r) {
            std::exit(3);
        }
        sink += r.value()->size();
    }));
    print_row("encode_character (clean, unchanged)", measure_median([&](std::size_t i) {
        auto r = encode_character(data.clean_decoded_chars[i]);
        if (!r) {
            std::exit(3);
        }
        sink += r.value()->size();
    }));
    print_row("encode_character (clean, 1-field edit)", measure_median([&](std::size_t i) {
        auto copy = data.clean_decoded_chars[i];
        copy.points.gold += 1;
        auto r = encode_character(copy);
        if (!r) {
            std::exit(3);
        }
        sink += r.value()->size();
    }));
    print_row("encode_character (unknown, 1-field edit)", measure_median([&](std::size_t i) {
        auto copy = data.unknown_decoded_chars[i];
        copy.points.gold += 1;
        auto r = encode_character(copy);
        if (!r) {
            std::exit(3);
        }
        sink += r.value()->size();
    }));

    print_row("encode_inventory (empty source)", measure_median([&](std::size_t i) {
        auto r = encode_inventory(data.fresh_invs[i]);
        if (!r) {
            std::exit(3);
        }
        sink += r.value()->size();
    }));
    print_row("encode_inventory (clean, unchanged)", measure_median([&](std::size_t i) {
        auto r = encode_inventory(data.clean_decoded_invs[i]);
        if (!r) {
            std::exit(3);
        }
        sink += r.value()->size();
    }));
    print_row("encode_inventory (clean, 1-field edit)", measure_median([&](std::size_t i) {
        auto copy = data.clean_decoded_invs[i];
        copy.gold += 1;
        auto r = encode_inventory(copy);
        if (!r) {
            std::exit(3);
        }
        sink += r.value()->size();
    }));
    print_row("encode_inventory (unknown, 1-field edit)", measure_median([&](std::size_t i) {
        auto copy = data.unknown_decoded_invs[i];
        copy.gold += 1;
        auto r = encode_inventory(copy);
        if (!r) {
            std::exit(3);
        }
        sink += r.value()->size();
    }));

    // Repository benchmarks on a real temp directory using AtomicFileStore + PlayerFiles.
    std::error_code error;
    const disk::path temp_root = disk::temp_directory_path(error)
        / ("rots-perf-bench-" + std::to_string(Clock::now().time_since_epoch().count()));
    if (error || !disk::create_directories(temp_root, error)) {
        std::cerr << "Failed to create temp dir: " << error.message() << "\n";
        return 4;
    }

    struct Cleanup {
        disk::path path;
        ~Cleanup()
        {
            std::error_code ignored;
            disk::remove_all(path, ignored);
        }
    } cleanup { temp_root };

    SilentLogger logger;
    EmptyCatalog catalog;
    AtomicFileStore files(temp_root, logger);
    PlayerFiles player_files(files);
    TimingCoordinator coordinator(files);
    TimingCharacterStore timed_chars(player_files);

    CharacterRepository repo(
        { player_files, timed_chars, player_files, player_files, coordinator }, catalog, logger);

    // Seed accounts and characters (clean decoded records for the first 30, unknown-ext for last 10).
    {
        auto guard = files.begin_write();
        if (!guard) {
            return 5;
        }
        for (const auto& account : data.accounts) {
            if (!player_files.save(**guard.value(), account)) {
                return 5;
            }
        }
        for (std::size_t i = 0; i < CHARACTER_COUNT; ++i) {
            const auto& email = data.emails[i / CHARACTERS_PER_ACCOUNT];
            const bool use_unknown = (i >= 30);
            const auto& ch
                = use_unknown ? data.unknown_decoded_chars[i] : data.clean_decoded_chars[i];
            const auto& inv
                = use_unknown ? data.unknown_decoded_invs[i] : data.clean_decoded_invs[i];
            if (!player_files.save_character(**guard.value(), email, ch)
                || !player_files.save_inventory(**guard.value(), { email, ch.name }, inv)) {
                return 5;
            }
        }
        if (!(*guard.value())->commit()) {
            return 5;
        }
    }

    if (!repo.rebuild_index()) {
        std::cerr << "rebuild_index failed\n";
        return 6;
    }

    std::cout << "\n--- CharacterRepository (real AtomicFileStore on /tmp) ---\n";
    print_row("load_for_login (40 chars)", measure_median([&](std::size_t i) {
        const auto& email = data.emails[i / CHARACTERS_PER_ACCOUNT];
        const auto& name = data.clean_decoded_chars[i].name;
        auto r = repo.load_for_login({ email, name });
        if (!r) {
            std::cerr << "load_for_login failed\n";
            std::exit(7);
        }
        sink += r.value()->character.level;
    }));

    // Prepare mutable copies with 1-field edit per round so saves really rewrite files.
    auto chars_to_save = data.clean_decoded_chars;
    auto invs_to_save = data.clean_decoded_invs;
    for (std::size_t i = 30; i < CHARACTER_COUNT; ++i) {
        chars_to_save[i] = data.unknown_decoded_chars[i];
        invs_to_save[i] = data.unknown_decoded_invs[i];
    }

    std::vector<TimingStats> save_total_rounds;
    std::vector<TimingStats> index_rounds;
    std::vector<TimingStats> save_char_rounds;
    std::vector<TimingStats> save_inv_rounds;
    std::vector<TimingStats> commit_rounds;

    // Warmup + measured rounds.
    for (std::size_t r = 0; r <= BENCHMARK_ROUNDS; ++r) {
        PhaseTimings phase;
        for (std::size_t i = 0; i < CHARACTER_COUNT; ++i) {
            chars_to_save[i].points.gold += 1;
            invs_to_save[i].gold += 1;
            const auto& email = data.emails[i / CHARACTERS_PER_ACCOUNT];
            const CharacterKey key { email, chars_to_save[i].name };

            timed_chars.last_load_ms = 0.0;
            timed_chars.last_save_char_ms = 0.0;
            timed_chars.last_save_inv_ms = 0.0;
            coordinator.last_commit_ms = 0.0;

            const auto start = Clock::now();
            const auto status = repo.save(key, chars_to_save[i], &invs_to_save[i]);
            const double elapsed = to_ms(Clock::now() - start);
            if (!status) {
                std::cerr << "save failed at i=" << i << "\n";
                return 8;
            }
            phase.total_save_ms.push_back(elapsed);
            phase.index_load_ms.push_back(timed_chars.last_load_ms);
            phase.save_character_ms.push_back(timed_chars.last_save_char_ms);
            phase.save_inventory_ms.push_back(timed_chars.last_save_inv_ms);
            phase.commit_ms.push_back(coordinator.last_commit_ms);
        }
        if (r > 0) {
            save_total_rounds.push_back(summarize(phase.total_save_ms));
            index_rounds.push_back(summarize(phase.index_load_ms));
            save_char_rounds.push_back(summarize(phase.save_character_ms));
            save_inv_rounds.push_back(summarize(phase.save_inventory_ms));
            commit_rounds.push_back(summarize(phase.commit_ms));
        }
    }

    print_row("repo.save total (30 clean + 10 unk)", median_stats(save_total_rounds));
    print_row("  - index_update load_character", median_stats(index_rounds));
    print_row("  - PlayerFiles::save_character", median_stats(save_char_rounds));
    print_row("  - PlayerFiles::save_inventory", median_stats(save_inv_rounds));
    print_row("  - TransactionGuard::commit", median_stats(commit_rounds));

    // Also measure 40 clean canonical characters directly (steady-state live autosave).
    {
        auto clean_chars = data.clean_decoded_chars;
        auto clean_invs = data.clean_decoded_invs;
        for (std::size_t i = 30; i < CHARACTER_COUNT; ++i) {
            const auto& email = data.emails[i / CHARACTERS_PER_ACCOUNT];
            auto guard = files.begin_write();
            if (!guard
                || !player_files.save_character(**guard.value(), email, clean_chars[i])
                || !player_files.save_inventory(
                    **guard.value(), { email, clean_chars[i].name }, clean_invs[i])
                || !(*guard.value())->commit()) {
                return 9;
            }
        }
        std::vector<TimingStats> clean_total;
        std::vector<TimingStats> clean_index;
        std::vector<TimingStats> clean_save_char;
        std::vector<TimingStats> clean_save_inv;
        std::vector<TimingStats> clean_commit;
        for (std::size_t r = 0; r <= BENCHMARK_ROUNDS; ++r) {
            PhaseTimings phase;
            for (std::size_t i = 0; i < CHARACTER_COUNT; ++i) {
                clean_chars[i].points.gold += 1;
                clean_invs[i].gold += 1;
                const auto& email = data.emails[i / CHARACTERS_PER_ACCOUNT];
                const CharacterKey key { email, clean_chars[i].name };

                timed_chars.last_load_ms = 0.0;
                timed_chars.last_save_char_ms = 0.0;
                timed_chars.last_save_inv_ms = 0.0;
                coordinator.last_commit_ms = 0.0;

                const auto start = Clock::now();
                const auto status = repo.save(key, clean_chars[i], &clean_invs[i]);
                const double elapsed = to_ms(Clock::now() - start);
                if (!status) {
                    std::cerr << "clean save failed at i=" << i << "\n";
                    return 10;
                }
                phase.total_save_ms.push_back(elapsed);
                phase.index_load_ms.push_back(timed_chars.last_load_ms);
                phase.save_character_ms.push_back(timed_chars.last_save_char_ms);
                phase.save_inventory_ms.push_back(timed_chars.last_save_inv_ms);
                phase.commit_ms.push_back(coordinator.last_commit_ms);
            }
            if (r > 0) {
                clean_total.push_back(summarize(phase.total_save_ms));
                clean_index.push_back(summarize(phase.index_load_ms));
                clean_save_char.push_back(summarize(phase.save_character_ms));
                clean_save_inv.push_back(summarize(phase.save_inventory_ms));
                clean_commit.push_back(summarize(phase.commit_ms));
            }
        }
        print_row("repo.save total (40 clean)", median_stats(clean_total));
        print_row("  - index_update load_character", median_stats(clean_index));
        print_row("  - PlayerFiles::save_character", median_stats(clean_save_char));
        print_row("  - PlayerFiles::save_inventory", median_stats(clean_save_inv));
        print_row("  - TransactionGuard::commit", median_stats(clean_commit));
    }

    return sink == 0 ? 1 : 0;
}
