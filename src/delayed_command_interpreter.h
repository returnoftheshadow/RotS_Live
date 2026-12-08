#pragma once

struct char_data;

namespace game_types {
// Executes the pending delayed action on a character once its wait timer expires.
class delayed_command_interpreter {
public:
    // Binds the interpreter to character (may be null, in which case run() is a no-op).
    delayed_command_interpreter(char_data* character);

    // Completes the character's pending delay via ::complete_delay if non-null.
    void run();

private:
    // Non-owning pointer to the character whose delayed command will run.
    char_data* m_character;
};
}
