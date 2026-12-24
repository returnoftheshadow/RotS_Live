#ifndef INTRUSIVE_LIST_RANGE_H
#define INTRUSIVE_LIST_RANGE_H

#include "list_iterator.h"

#include <type_traits>

namespace intrusive {

// Non-owning range over an intrusive list for range-for and standard algorithms, walked with
// Iterator. Construct at the point of use; a stored range becomes stale if the head is removed.
template <typename Iterator>
class list_range {
public:
    // Iterator and element types exposed by begin() and end().
    using iterator = Iterator;
    using value_type = typename Iterator::value_type;
    using reference = typename Iterator::reference;
    using pointer = typename Iterator::pointer;
    using difference_type = typename Iterator::difference_type;

    // Constructs a range starting at head; a null head is the empty list.
    constexpr explicit list_range(pointer head) noexcept
        : head_(head)
    {
    }

    // Returns the first node, or end() when the list is empty.
    constexpr Iterator begin() const noexcept { return Iterator(head_); }

    // Returns the end of the list.
    constexpr Iterator end() const noexcept { return Iterator(); }

    // Reports whether the list has no nodes.
    constexpr bool empty() const noexcept { return head_ == nullptr; }

    // Returns a plain reference to the first node. The list must not be empty.
    constexpr std::remove_pointer_t<pointer>& front() const noexcept { return *head_; }

private:
    // The first node; null for the empty list.
    pointer head_;
};

// The range each() returns for the list linked through `Link`.
template <auto Link>
using list_view = list_range<list_iterator<Link>>;

// As list_view, walked with the const iterator.
template <auto Link>
using const_list_view = list_range<list_iterator<Link, true>>;

} // namespace intrusive

#endif // INTRUSIVE_LIST_RANGE_H
