#include "msdp_autoexits_bit.h"

#include "msdp_mode.h"

void replace_autoexits_msdp_bit(char_data& character, std::time_t saved_last_logon)
{
    if (saved_last_logon >= MSDP_PREFERENCE_INTRODUCED_AT) {
        return;
    }

    const msdp_mode saved_mode = msdp_mode_of(character);
    if (saved_mode == msdp_mode::off) {
        return;
    }

    set_msdp_mode(character, NEW_CHARACTER_MSDP_MODE);
}
