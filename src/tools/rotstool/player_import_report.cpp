#include "player_import_report.h"
#include <ostream>

namespace rotstool {
using namespace rots::storage_fs;
using rots::legacy_player_codec::InventorySection;
namespace {
    std::string_view label(HoldReason value)
    {
        switch (value) {
        case HoldReason::MISSING_PLAYER:
            return "MISSING_PLAYER";
        case HoldReason::MISSING_INVENTORY:
            return "MISSING_INVENTORY";
        case HoldReason::MISSING_EXPLOITS:
            return "MISSING_EXPLOITS";
        case HoldReason::INVALID_PLAYER:
            return "INVALID_PLAYER";
        case HoldReason::INVALID_INVENTORY:
            return "INVALID_INVENTORY";
        case HoldReason::INVALID_EXPLOITS:
            return "INVALID_EXPLOITS";
        case HoldReason::AMBIGUOUS_VERSION:
            return "AMBIGUOUS_VERSION";
        case HoldReason::NAME_CONFLICT:
            return "NAME_CONFLICT";
        case HoldReason::ID_CONFLICT:
            return "ID_CONFLICT";
        case HoldReason::POSSIBLY_OWNED:
            return "POSSIBLY_OWNED";
        case HoldReason::STRAY_FILE:
            return "STRAY_FILE";
        case HoldReason::UNPORTABLE_NAME:
            return "UNPORTABLE_NAME";
        case HoldReason::UNEXPECTED_FILE:
            return "UNEXPECTED_FILE";
        }
        return "UNKNOWN";
    }

    std::string_view label(PlayerImportRefusal::Reason value)
    {
        using Reason = PlayerImportRefusal::Reason;
        switch (value) {
        case Reason::DUPLICATE_KEY:
            return "DUPLICATE_KEY";
        case Reason::INVALID_ACCOUNT:
            return "INVALID_ACCOUNT";
        case Reason::MISSING_ACCOUNT:
            return "MISSING_ACCOUNT";
        case Reason::SHARED_ACCOUNT:
            return "SHARED_ACCOUNT";
        case Reason::SHARED_CHARACTER:
            return "SHARED_CHARACTER";
        case Reason::INVALID_VAULT:
            return "INVALID_VAULT";
        case Reason::UNPORTABLE_NAME:
            return "UNPORTABLE_NAME";
        case Reason::HASH_FAILED:
            return "HASH_FAILED";
        }
        return "UNKNOWN";
    }

    // Names what a rescue lost: the first damaged section and all after it.
    std::string_view label(InventorySection value)
    {
        switch (value) {
        case InventorySection::BOARD_POINTS:
            return "board_points,aliases,followers";
        case InventorySection::ALIASES:
            return "aliases,followers";
        case InventorySection::FOLLOWERS:
            return "followers";
        }
        return "unknown";
    }

    // Returns the name of the snapshot file at a one-based position, or an empty one.
    InputName name_at(const std::vector<SnapshotFile>& snapshot, std::size_t position) noexcept
    {
        InputName name;
        if (position > 0 && position <= snapshot.size()) {
            name.assign_key(snapshot[position - 1].key);
        }
        return name;
    }
} // namespace

void PlayerImportReport::record(const FileIssue& issue) noexcept
{
    // Output names repeat character names and emails, so only the operation is kept.
    const std::string_view reason = rotstool::label(issue.reason);
    failures.append({ current, reason, { }, issue.action, issue.platform_error }, issue.reason);
}

void PlayerImportReport::reject(std::string_view reason) noexcept
{
    failures.append({ current, reason, { }, { }, 0 });
}

void PlayerImportReport::reject(
    const std::vector<PlayerSnapshotReader::Problem>& problems) noexcept
{
    for (const PlayerSnapshotReader::Problem& problem : problems) {
        InputName name;
        name.assign(problem.file);
        failures.append({ current, problem.reason, name, { }, problem.system });
    }
}

void PlayerImportReport::reject(
    const PlayerImportRefusal& refusal, const std::vector<SnapshotFile>& snapshot) noexcept
{
    const std::string_view reason = label(refusal.reason);
    const InputName name = name_at(snapshot, refusal.position);
    failures.append({ current, reason, name, { }, 0 });
}

void PlayerImportReport::describe(
    const PlayerImportPlan& plan, const std::vector<SnapshotFile>& snapshot)
{
    for (const HeldEntry& entry : plan.held) {
        Notice notice;
        notice.input = name_at(snapshot, entry.position);
        notice.detail = label(entry.reason);
        notice.character.assign_key(entry.character);
        held.push_back(notice);
    }

    for (const RescuedEntry& entry : plan.rescued) {
        Notice notice;
        notice.input = name_at(snapshot, entry.position);
        notice.detail = label(entry.first_lost);
        rescued.push_back(notice);
    }
    counts = plan.counts;
    files = plan.outputs.size();
    planned = true;
}

void PlayerImportReport::print(int code, std::ostream& out, std::ostream& err) const noexcept
{
    const PublicationDecision* decision = publication_decision(code);
    if (!decision) {
        return;
    }

    try {
        for (const Notice& notice : held) {
            err << "HELD players file=";
            notice.input.print(err);
            if (!notice.character.empty()) {
                err << " character=";
                notice.character.print(err);
            }
            err << " reason=" << notice.detail << '\n';
        }

        for (const Notice& notice : rescued) {
            err << "RESCUED players file=";
            notice.input.print(err);
            err << " lost=" << notice.detail << '\n';
        }

        failures.each([&err](const Failure& failure) {
            err << "ERROR " << rotstool::label(failure.phase) << " players";
            if (!failure.input.empty()) {
                err << " file=";
                failure.input.print(err);
            }

            if (!failure.action.empty()) {
                err << " operation=" << failure.action;
            }

            if (failure.system) {
                err << " system=" << failure.system;
            }
            err << " reason=" << failure.reason << '\n';
        });
        err << decision->advice << '\n';
    } catch (...) {
        // The decision is final. A broken diagnostic stream must not prevent the summary.
    }

    try {
        out << "exit=" << code << ' ' << decision->states << " errors=" << failures.observed()
            << " omitted=" << failures.omitted();
        if (planned) {
            out << " files=" << files << " accounts=" << counts.accounts
                << " vaults=" << counts.vaults << " owned=" << counts.owned
                << " unclaimed=" << counts.unclaimed << " staff_only=" << counts.staff_only
                << " without_inventory=" << counts.without_inventory
                << " without_history=" << counts.without_history << " held=" << held.size() << " rescued=" << rescued.size()
                << " leftovers=" << counts.leftovers << " orphans=" << counts.orphans
                << " archived=" << counts.archived << " unrelated=" << counts.unrelated;
        }
        out << '\n';
    } catch (...) {
        // Reporting cannot cause publication to be retried.
    }
}

} // namespace rotstool
