#pragma once
// This file exists for Game-Specific basic utility functions that can be shared by everything.

namespace utils {
// Returns true if every bit set in `bit` is also set in `flag`.
template <class T>
bool is_set(T flag, T bit)
{
    return (flag & bit) == bit;
}

// Sets the bits in `bit` on `var`.
// Bug: `var` is taken by value, so only the local copy changes; the caller is unaffected.
template <class T>
void set_bit(T var, T bit)
{
    var |= bit;
}

// Clears the bits in `bit` from `var`.
// Bug: `var` is taken by value, so only the local copy changes; the caller is unaffected.
template <class T>
void remove_bit(T var, T bit)
{
    var &= ~bit;
}

// Flips the bits in `bit` on `var`.
// Bug: `var` is taken by value, so only the local copy changes; the caller is unaffected.
template <class T>
void toggle_bit(T var, T bit)
{
    var = var ^ bit;
}
}
