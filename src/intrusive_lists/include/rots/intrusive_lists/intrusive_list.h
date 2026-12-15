#pragma once

namespace rots::intrusive_lists {

// One membership on a stable, caller-owned node. Use separate hooks for simultaneous lists.
template <class Node>
struct Hook {
    Hook() = default;
    Hook(const Hook&) = delete;
    Hook& operator=(const Hook&) = delete;
    // Adjacent nodes, or null at the respective endpoints.
    Node* predecessor() const { return previous; }
    Node* successor() const { return next; }

private:
    template <class Member, Hook<Member> Member::* Link>
    friend class IntrusiveList;

    Node* previous = nullptr; // Predecessor, null at the head.
    Node* next = nullptr; // Successor, null at the tail.
    const void* owner = nullptr; // List identity, including for a singleton.
};

// Non-owning doubly linked sequence. Linked nodes must outlive membership.
// Destroying the list detaches remaining hooks.
template <class Node, Hook<Node> Node::* Link>
class IntrusiveList {
public:
    IntrusiveList() = default;
    IntrusiveList(const IntrusiveList&) = delete;
    IntrusiveList& operator=(const IntrusiveList&) = delete;

    ~IntrusiveList()
    {
        while (head) {
            erase(*head);
        }
    }

    // First node, or null for an empty list.
    Node* front() const { return head; }
    // Last node, or null for an empty list.
    Node* back() const { return tail; }

    // Append a detached hook. A linked hook remains untouched and returns false.
    [[nodiscard]] bool push_back(Node& node)
    {
        auto& hook = node.*Link;
        if (hook.owner) {
            return false;
        }
        hook.owner = this;
        hook.previous = tail;
        if (tail) {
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
        auto& hook = node.*Link;
        if (hook.owner != this) {
            return false;
        }
        if (hook.previous) {
            (hook.previous->*Link).next = hook.next;
        } else {
            head = hook.next;
        }
        if (hook.next) {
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
