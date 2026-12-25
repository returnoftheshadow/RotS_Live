#ifndef INTRUSIVE_REMOVABLE_ITERATOR_H
#define INTRUSIVE_REMOVABLE_ITERATOR_H

#include "link_traits.h"
#include "node_ref.h"

#include <cstddef>
#include <iterator>

namespace intrusive {

// Input iterator over an intrusive list linked through Link that supports unlinking or freeing the
// current node before advancing (see each_removable for traversal requirements).
template <auto Link>
class removable_iterator {
    // The struct the list links together.
    using node_type = detail::node_of<Link>;

public:
    // Standard iterator member types.
    using iterator_category = std::input_iterator_tag;
    using value_type = node_type;
    using difference_type = std::ptrdiff_t;
    using pointer = node_type*;
    using reference = node_ref<node_type>;

    // Constructs the end iterator for any list linked through Link.
    constexpr removable_iterator() noexcept = default;

    // Starts at node; a null node constructs the end iterator.
    constexpr explicit removable_iterator(pointer node) noexcept
        : node_(node)
        , next_(link_of(node))
    {
    }

    // Standard input-iterator operations; advancing moves to the node that followed on arrival.
    // Dereferencing or incrementing end() is undefined.
    constexpr reference operator*() const noexcept { return reference(node_); }
    constexpr pointer operator->() const noexcept { return node_; }

    constexpr removable_iterator& operator++() noexcept
    {
        node_ = next_;
        next_ = link_of(node_);
        return *this;
    }

    constexpr removable_iterator operator++(int) noexcept
    {
        removable_iterator previous = *this;
        ++*this;
        return previous;
    }

    friend constexpr bool operator==(const removable_iterator& left,
        const removable_iterator& right) noexcept
    {
        return left.node_ == right.node_;
    }

    friend constexpr bool operator!=(const removable_iterator& left,
        const removable_iterator& right) noexcept
    {
        return left.node_ != right.node_;
    }

    // Returns the current node pointer, or null at the end.
    constexpr pointer get() const noexcept { return node_; }

private:
    // Returns the node after node, or null when node is null.
    static constexpr pointer link_of(pointer node) noexcept
    {
        if (node == nullptr) {
            return nullptr;
        }
        return node->*Link;
    }

    // The node the iterator is at; null at the end.
    pointer node_ = nullptr;
    // The node after node_, read on arriving at node_; null when node_ is the last or the end.
    pointer next_ = nullptr;
};

} // namespace intrusive

#endif // INTRUSIVE_REMOVABLE_ITERATOR_H
