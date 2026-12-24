#pragma once
// Bitmask test and mutation helpers shared across game types.

namespace utils {
// Returns true if every bit set in `bit` is also set in `flag`.
template <class T>
bool is_set(T flag, T bit)
{
    return (flag & bit) == bit;
}

// Sets the bits in `bit` on `in_out_flags`.
template <class T>
void set_bit(T& in_out_flags, T bit)
{
    in_out_flags |= bit;
}

// Clears the bits in `bit` from `in_out_flags`.
template <class T>
void remove_bit(T& in_out_flags, T bit)
{
    in_out_flags &= ~bit;
}

// Flips the bits in `bit` on `in_out_flags`.
template <class T>
void toggle_bit(T& in_out_flags, T bit)
{
    in_out_flags ^= bit;
}
} // namespace utils
