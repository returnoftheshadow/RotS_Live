#pragma once

#include <list>
#include <vector>

struct char_data;

namespace game_types {
// Unused replacement for comm.cpp's waiting_list: nothing calls create(), instance(), or
// update(); live delays run through process_waiting_list().
class wait_list {
public:
    // Initializes the wait_list singleton and stores its address in m_pInstance.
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

    // Applies a generic AFF_WAITING delay of cycle pulses (priority 50, no command).
    // No-op if character is null.
    void wait_state(char_data* character, int cycle);

    // Shorthand for wait_state_full with delay_flag = affect_flag, ch_num = 0,
    // argument = NULL, and data_type = TARGET_IGNORE. No-op if character is null.
    void wait_state_brief(char_data* character, int cycle,
        int command, int sub_command, int priority, long affect_flag);

    // Schedules or updates a delayed command on character for cycle pulses, resolving
    // priority against any active delay and moving character to the back of m_waitingList.
    // No-op if character is null.
    void wait_state_full(char_data* character, int cycle, int command,
        int sub_command, int priority, int delay_flag, int ch_num,
        void* argument, long affect_flag, signed char data_type);

    // Clears wait flags and delay counters, and queues wait_ch for removal on the next
    // update(). No-op if wait_ch is null.
    void abort_delay(char_data* wait_ch);

    // Clears wait flags and wait_value, then executes the character's pending delay
    // via delayed_command_interpreter. No-op if ch is null.
    void complete_delay(char_data* ch);

    // Advances all active delays by one pulse, sends wait-wheel spinner frames,
    // completes expired delays, and flushes m_pendingDeletes.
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
