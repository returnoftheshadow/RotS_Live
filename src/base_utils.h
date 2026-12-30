#pragma once
// This file exists for Game-Specific basic utility functions that can be shared by everything.

namespace utils {
// Returns true if every bit set in `bit` is also set in `flag`.
template <class T>
bool is_set(T flag, T bit)
{
    return (flag & bit) == bit;
}

// Sets the bits in `bit` on `out_flags`.
template <class T>
void set_bit(T& out_flags, T bit)
{
    out_flags |= bit;
}

// Clears the bits in `bit` from `out_flags`.
template <class T>
void remove_bit(T& out_flags, T bit)
{
    out_flags &= ~bit;
}

// Flips the bits in `bit` on `out_flags`.
template <class T>
void toggle_bit(T& out_flags, T bit)
{
    out_flags ^= bit;
}
}
