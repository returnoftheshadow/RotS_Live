#pragma once

#include <list>
#include <vector>

struct char_data;

namespace game_types {
// Unused replacement for comm.cpp's waiting_list: nothing calls create(), instance(), or
// update(); live delays run through process_waiting_list().
class wait_list {
public:
    // Initializes the wait_list singleton.
    static void create()
    {
        static wait_list theInstance;
        m_pInstance = &theInstance;
    }

    // Returns the wait_list singleton instance; requires create() to have been called.
    // Bug: if m_pInstance is null, both branches below are empty and *m_pInstance
    // dereferences null.
    static wait_list& instance()
    {
        if (!m_pInstance) {
            if (m_bDestroyed) {
                // Singleton was already destroyed.
            } else {
                // create() has not been called yet.
            }
        }
        return *m_pInstance;
    }

    // Applies a generic wait delay of cycle pulses to character. No-op if character is null.
    void wait_state(char_data* character, int cycle);

    // Schedules a delayed command on character with default target parameters. No-op if null.
    void wait_state_brief(char_data* character, int cycle,
        int command, int sub_command, int priority, long affect_flag);

    // Schedules or updates a delayed command on character for cycle pulses, resolving priority
    // against any active delay. No-op if character is null.
    void wait_state_full(char_data* character, int cycle, int command,
        int sub_command, int priority, int delay_flag, int ch_num,
        void* argument, long affect_flag, signed char data_type);

    // Cancels wait_ch's active delay and schedules removal from the wait list. No-op if null.
    void abort_delay(char_data* wait_ch);

    // Finishes ch's active wait state and executes their pending delayed command.
    // No-op if ch is null.
    void complete_delay(char_data* ch);

    // Called once per game pulse to advance active delays and complete expired ones.
    void update();

private:
    // Returns true if ch is currently in m_waitingList.
    bool in_waiting_list(const char_data* ch);

private:
    // TODO(dgurley):  Use a more efficient data structure once you
    //  figure out what the access pattern is.
    typedef std::list<char_data*> wait_list_type;
    typedef wait_list_type::iterator wait_list_iter;
    // Characters currently waiting on an active delay timer.
    wait_list_type m_waitingList;

    typedef std::list<char_data*> delete_list_type;
    typedef delete_list_type::iterator delete_list_iter;
    // Characters queued by abort_delay for deferred removal at the start of update().
    delete_list_type m_pendingDeletes;

    // TODO(dgurley):  Switch m_waitingList to a std::vector and m_pendingDeletes
    // to a set and implement an algorithm using 'remove-if' on the vector.
    // It's just a pain to do it atm without lambdas.
    /*
                std::vector<char_data*> m_waitingList;
                std::unordered_set<char_data> m_pendingDeletes;
                */

    // Deleted functions.
    // Don't put definitions in here so trying to do them will cause a compile error.
    wait_list(const wait_list&);
    wait_list& operator=(const wait_list&);

    /// Constructor/Destructor
    wait_list();
    ~wait_list();

    /// Instance of the singleton, and lifetime management.
    static wait_list* m_pInstance;
    static bool m_bDestroyed;
};
}
