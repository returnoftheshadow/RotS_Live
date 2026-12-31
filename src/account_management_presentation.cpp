#include "account_management_presentation.h"

#include "account_management.h"
#include "roster_cache.h"
#include "rots/roster_order/roster_order.h"

#include <cstdio>
#include <ctime>
#include <limits>
#include <sstream>

extern char* race_abbrevs[];

namespace account {

namespace {
    namespace roster = rots::roster_order;

    // Returns the race abbreviation for race, or "??" if out of bounds or null.
    const char* safe_race_abbrev(int race)
    {
        if (race < 0 || race >= MAX_RACES + 40 || ::race_abbrevs[race] == nullptr)
            return "??";
        return ::race_abbrevs[race];
    }

    std::string format_account_character_short_entry(size_t display_row,
        const std::string& character_name, const roster_cache::RosterSummary& summary)
    {
        const std::string display_name = format_character_name_for_display(character_name);

        char line[256];
        if (!summary.readable) {
            std::snprintf(line, sizeof(line), "%zu) [ ?? ???] %-12.12s", display_row, display_name.c_str());
            return line;
        }

        std::snprintf(line, sizeof(line), "%zu) [%3d %s] %-12.12s", display_row,
            summary.level, safe_race_abbrev(summary.race), display_name.c_str());
        return line;
    }

    // Side ordering: gods, lights, darks, third side. Derived from race, never stored.
    int side_rank_for_race(int race)
    {
        return static_cast<int>(roster::roster_side(race));
    }

    // Side rank reserved for characters whose file could not be read. They have no race and so no
    // side; ordered_roster_indices already sorts them last, and this keeps them out of a real
    // side's section rather than silently padding one.
    constexpr int kUnreadableSideRank = 99;

    const char* side_section_label(int side_rank)
    {
        switch (side_rank) {
        case 0:
            return "Gods";
        case 1:
            return "Good";
        case 2:
            return "Evil";
        case 3:
            return "Third Side";
        default:
            return "Unavailable";
        }
    }

    int side_rank_for_summary(const roster_cache::RosterSummary& summary)
    {
        return summary.readable ? side_rank_for_race(summary.race) : kUnreadableSideRank;
    }

    const char* roster_filter_label(RosterFilter filter)
    {
        switch (filter) {
        case RosterFilter::Warrior:
            return "Warrior";
        case RosterFilter::Ranger:
            return "Ranger";
        case RosterFilter::Mystic:
            return "Mystic";
        case RosterFilter::Mage:
            return "Mage";
        default:
            return "";
        }
    }

    char roster_filter_key(RosterFilter filter)
    {
        switch (filter) {
        case RosterFilter::Warrior:
            return 'W';
        case RosterFilter::Ranger:
            return 'R';
        case RosterFilter::Mystic:
            return 'T';
        case RosterFilter::Mage:
            return 'M';
        default:
            return ' ';
        }
    }

    // Formats the two-column character roster using ordered_roster_indices, adding side section
    // headers for RosterSort::Side and a count/filter footer.
    std::string format_account_character_short_roster(const std::string& root_directory,
        const AccountData& account, RosterSort sort, RosterFilter filter)
    {
        if (account.characters.empty())
            return "\n\rNo linked characters yet.\n\r";

        const std::vector<size_t> indices = ordered_roster_indices(root_directory, account, sort, filter);
        if (indices.empty())
            return "\n\rNo linked characters match that filter.\n\r";

        std::ostringstream output;
        // Track column per section so odd sections align cleanly; row numbers stay continuous.
        size_t column = 0;
        int previous_side_rank = -1;
        for (size_t row = 0; row < indices.size(); ++row) {
            roster_cache::RosterSummary summary {};
            roster_cache::get(root_directory, account.account_name, account.characters[indices[row]], &summary);

            if (sort == RosterSort::Side) {
                const int side_rank = side_rank_for_summary(summary);
                if (side_rank != previous_side_rank) {
                    if (column % 2 != 0)
                        output << "\n\r";
                    if (previous_side_rank != -1)
                        output << "\n\r";
                    output << "-- " << side_section_label(side_rank) << " --\n\r";
                    previous_side_rank = side_rank;
                    column = 0;
                }
            }

            output << format_account_character_short_entry(row + 1, account.characters[indices[row]], summary);
            ++column;
            if (column % 2 == 0)
                output << "\n\r";
        }

        if (column % 2 != 0)
            output << "\n\r";

        output << "\n\r";
        if (filter != RosterFilter::None) {
            // Never let a filtered roster be mistaken for the whole roster.
            output << indices.size() << " of " << account.characters.size()
                   << " characters shown (" << roster_filter_label(filter) << ").  Press "
                   << roster_filter_key(filter) << " to clear.\n\r";
        } else {
            if (account.characters.size() > indices.size())
                output << "... and " << (account.characters.size() - indices.size()) << " more\n\r\n\r";
            output << indices.size() << " character" << (indices.size() == 1 ? "" : "s") << " displayed.\n\r";
        }
        return output.str();
    }

    std::string format_account_timestamp(long timestamp)
    {
        if (timestamp <= 0)
            return "Never";

        if (timestamp > static_cast<long>(std::numeric_limits<time_t>::max()))
            return "Invalid";

        time_t raw_time = static_cast<time_t>(timestamp);
        struct tm broken_down_time {};
        if (gmtime_r(&raw_time, &broken_down_time) == nullptr)
            return "Invalid";

        char buffer[64];
        size_t formatted_length = strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &broken_down_time);
        if (formatted_length == 0)
            return "Invalid";

        return std::string(buffer) + " UTC";
    }
} // namespace

std::string format_account_character_prompt(const std::string& root_directory,
    const AccountData& account, RosterSort sort, RosterFilter filter)
{
    std::ostringstream output;
    output << "\n\rLinked characters for your account:\n\r";
    output << format_account_character_short_roster(root_directory, account, sort, filter);
    output << "\n\rSort: (A)-Z  (L)evel  ra(C)e  (S)ide      Show only: (W)arrior (R)anger (T)mystic (M)age\n\r";
    output << "0) Back to Account Menu.\n\r";
    output << "\n\rCharacter number or name: ";
    return output.str();
}

std::string format_account_character_list(const std::string& root_directory,
    const AccountData& account, RosterSort sort)
{
    if (account.characters.empty())
        return "\n\rNo linked characters yet.\n\r";

    std::ostringstream output;
    output << "\n\rLinked characters:\n\r";
    output << format_account_character_short_roster(root_directory, account, sort, RosterFilter::None);
    return output.str();
}

std::string format_account_login_failure_notice(const AccountData& account)
{
    if (account.failed_login_count <= 0)
        return std::string();

    std::ostringstream output;
    output << "\n\r" << account.failed_login_count << " FAILED LOGIN ATTEMPT"
           << (account.failed_login_count == 1 ? "" : "S") << " SINCE YOUR LAST SUCCESSFUL LOGIN.\n\r";

    if (account.failed_login_last_at > 0) {
        output << "Most recent: " << format_account_timestamp(account.failed_login_last_at);
        if (!account.failed_login_last_host.empty())
            output << " from " << account.failed_login_last_host;
        output << "\n\r";
    }

    return output.str();
}

std::string format_account_summary(const AccountData& account)
{
    std::ostringstream output;
    output << "Account email: " << account.normalized_email << "\n\r";
    output << "Internal name: " << account.account_name << "\n\r";
    output << "Email verified: " << (account.email_verified ? "yes" : "no") << "\n\r";
    if (account.email_verified) {
        output << "Verified by: " << account.email_verified_by << "\n\r";
        output << "Verified at: " << format_account_timestamp(account.email_verified_at) << "\n\r";
    } else if (!account.verification_code_hash.empty()) {
        output << "Verification code sent at: " << format_account_timestamp(account.verification_code_sent_at) << "\n\r";
        output << "Verification code expires at: " << format_account_timestamp(account.verification_code_expires_at) << "\n\r";
        output << "Verification attempts: " << account.verification_attempt_count << "\n\r";
    }
    output << "Blocked: " << (account.blocked ? "yes" : "no") << "\n\r";
    if (account.blocked) {
        output << "Blocked by: " << account.blocked_by << "\n\r";
        output << "Block reason: " << account.block_reason << "\n\r";
        output << "Blocked at: " << format_account_timestamp(account.blocked_at) << "\n\r";
    }
    output << "Created: " << format_account_timestamp(account.created_at) << "\n\r";
    output << "Updated: " << format_account_timestamp(account.updated_at) << "\n\r";
    if (!account.password_reset_by.empty()) {
        output << "Password reset by: " << account.password_reset_by << "\n\r";
        output << "Password reset at: " << format_account_timestamp(account.password_reset_at) << "\n\r";
    }
    output << "Characters (" << account.characters.size() << "): ";
    if (account.characters.empty()) {
        output << "(none)";
    } else {
        for (size_t index = 0; index < account.characters.size(); ++index) {
            if (index > 0)
                output << ", ";
            output << account.characters[index];
        }
    }
    output << "\n\r";
    return output.str();
}

} // namespace account
