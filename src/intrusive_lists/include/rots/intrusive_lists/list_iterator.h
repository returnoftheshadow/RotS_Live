#ifndef INTRUSIVE_LIST_ITERATOR_H
#define INTRUSIVE_LIST_ITERATOR_H

#include "link_traits.h"
#include "node_ref.h"

#include <cstddef>
#include <iterator>
#include <type_traits>

namespace intrusive {

// Forward iterator over an intrusive list linked through Link. Iterators from lists with different
// links cannot be compared. See reference for the dereferenced element type.
template <auto Link, bool IsConst = false>
class list_iterator {
    // The struct the list links together.
    using node_type = detail::node_of<Link>;

public:
    // Standard iterator member types.
    using iterator_category = std::forward_iterator_tag;
    using value_type = node_type;
    using difference_type = std::ptrdiff_t;
    using pointer = std::conditional_t<IsConst, const node_type*, node_type*>;
    using reference = std::conditional_t<IsConst, const node_type&, node_ref<node_type>>;

    // Constructs the end iterator for any list linked through Link.
    constexpr list_iterator() noexcept = default;

    // Starts at node; a null node constructs the end iterator.
    constexpr explicit list_iterator(pointer node) noexcept
        : node_(node)
    {
    }

    // Converts a mutable iterator to a const iterator.
    template <bool OtherIsConst, typename = std::enable_if_t<IsConst && !OtherIsConst>>
    constexpr list_iterator(const list_iterator<Link, OtherIsConst>& other) noexcept
        : node_(other.get())
    {
    }

    // Standard forward-iterator operations. Dereferencing or incrementing end() is undefined.
    constexpr reference operator*() const noexcept
    {
        if constexpr (IsConst) {
            return *node_;
        } else {
            return reference(node_);
        }
    }

    constexpr pointer operator->() const noexcept { return node_; }

    constexpr list_iterator& operator++() noexcept
    {
        node_ = node_->*Link;
        return *this;
    }

    constexpr list_iterator operator++(int) noexcept
    {
        list_iterator previous = *this;
        ++*this;
        return previous;
    }

    friend constexpr bool operator==(const list_iterator& left, const list_iterator& right) noexcept
    {
        return left.node_ == right.node_;
    }

    friend constexpr bool operator!=(const list_iterator& left, const list_iterator& right) noexcept
    {
        return left.node_ != right.node_;
    }

    // Returns the current node pointer, or null at the end.
    constexpr pointer get() const noexcept { return node_; }

private:
    // The node the iterator is at; null at the end.
    pointer node_ = nullptr;
};

} // namespace intrusive

#endif // INTRUSIVE_LIST_ITERATOR_H
