#ifndef ROTS_INTRUSIVE_LISTS_INTRUSIVE_LIST_H
#define ROTS_INTRUSIVE_LISTS_INTRUSIVE_LIST_H

namespace rots::intrusive_lists {

// One membership on a stable, caller-owned node. Use separate hooks for simultaneous lists.
template <class Node>
struct Hook {
    Hook() = default;
    Hook(const Hook&) = delete;
    Hook& operator=(const Hook&) = delete;
    // The neighbouring nodes; null at the ends of the list and while detached.
    Node* predecessor() const { return previous; }
    Node* successor() const { return next; }

private:
    template <class Member, Hook<Member> Member::* Link>
    friend class IntrusiveList;

    // Neighbours in the owning list, as predecessor() and successor() report them.
    Node* previous = nullptr;
    Node* next = nullptr;

    // The list this hook is linked into; null while detached.
    const void* owner = nullptr;
};

// Non-owning doubly linked sequence. Linked nodes must outlive membership.
// Destroying the list detaches remaining hooks.
template <class Node, Hook<Node> Node::* Link>
class IntrusiveList {
public:
    IntrusiveList() = default;
    IntrusiveList(const IntrusiveList&) = delete;
    IntrusiveList& operator=(const IntrusiveList&) = delete;

    // Detaches all remaining hooks from this list.
    ~IntrusiveList()
    {
        while (head != nullptr) {
            erase(*head);
        }
    }

    // First node, or null for an empty list.
    Node* front() const { return head; }
    // Last node, or null for an empty list.
    Node* back() const { return tail; }

    // Appends node. Returns false, changing nothing, when its hook is already in this or another
    // list.
    [[nodiscard]] bool push_back(Node& node)
    {
        Hook<Node>& hook = node.*Link;
        if (hook.owner != nullptr) {
            return false;
        }
        hook.owner = this;
        hook.previous = tail;
        if (tail != nullptr) {
            (tail->*Link).next = &node;
        } else {
            head = &node;
        }
        tail = &node;
        return true;
    }

    // Detach in constant time. Return false if this list does not contain node.
    bool erase(Node& node)
    {
        Hook<Node>& hook = node.*Link;
        if (hook.owner != this) {
            return false;
        }

        if (hook.previous != nullptr) {
            (hook.previous->*Link).next = hook.next;
        } else {
            head = hook.next;
        }

        if (hook.next != nullptr) {
            (hook.next->*Link).previous = hook.previous;
        } else {
            tail = hook.previous;
        }
        hook.previous = nullptr;
        hook.next = nullptr;
        hook.owner = nullptr;
        return true;
    }

private:
    Node* head = nullptr; // First member for forward walks.
    Node* tail = nullptr; // Last member for constant-time append.
};

} // namespace rots::intrusive_lists

#endif
