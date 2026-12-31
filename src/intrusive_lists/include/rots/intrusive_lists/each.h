#ifndef INTRUSIVE_EACH_H
#define INTRUSIVE_EACH_H

#include "link_traits.h"
#include "list_iterator.h"
#include "list_range.h"
#include "removable_iterator.h"

#include <cstddef>

// Non-owning ranges over intrusive singly linked lists, selected by pointer-to-member link.
namespace intrusive {

// Returns a range over the list starting at head, linked through Link; a null head is empty.
// The visited node must remain linked into this list when each body iteration ends; other nodes
// may be unlinked or freed during iteration.
template <auto Link>
constexpr list_view<Link> each(detail::node_of<Link>* head) noexcept
{
    return list_view<Link>(head);
}

// As each() above, for a const head; the elements are const references.
template <auto Link>
constexpr const_list_view<Link> each(const detail::node_of<Link>* head) noexcept
{
    return const_list_view<Link>(head);
}

// The empty list, for a literal nullptr, which would otherwise match both overloads above.
template <auto Link>
constexpr list_view<Link> each(std::nullptr_t) noexcept
{
    return list_view<Link>(nullptr);
}

// As each(), for a body that may unlink or free the visited node. The following node must survive
// and remain in the list; a node inserted directly after the visited one is skipped.
//
// Neither each() nor each_removable() handles a body that can remove both the visited and the
// following node (for example, a kill that extracts other combatants, or extracting a container
// whose contents follow it in the same list). Keep a cursor the removal repairs, restart the walk,
// or defer the removal instead.
template <auto Link>
constexpr list_range<removable_iterator<Link>> each_removable(detail::node_of<Link>* head) noexcept
{
    return list_range<removable_iterator<Link>>(head);
}

} // namespace intrusive

#endif // INTRUSIVE_EACH_H
