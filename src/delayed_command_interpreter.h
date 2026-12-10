#pragma once

struct char_data;

namespace game_types {
// Executes a character's pending delayed action once its wait timer expires.
class delayed_command_interpreter {
public:
    // Binds the interpreter to character (may be null, in which case run() is a no-op).
    delayed_command_interpreter(char_data* character);

    // Executes the bound character's pending delayed action if non-null.
    void run();

private:
    // Non-owning pointer to the character whose delayed command will run.
    char_data* m_character;
};
}
