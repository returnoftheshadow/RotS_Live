#ifndef INTRUSIVE_LINK_TRAITS_H
#define INTRUSIVE_LINK_TRAITS_H

namespace intrusive::detail {

// Recovers Node from a link of type `Node* Node::*`. Any other template argument fails at the
// point of use with an incomplete link_traits specialization.
template <typename Link>
struct link_traits;

// Specialization for a pointer-to-member link pointing to the next Node.
template <typename Node>
struct link_traits<Node * Node::*> {
    // The struct the list links together.
    using node_type = Node;
};

// The node type of the list linked through `Link`.
template <auto Link>
using node_of = typename link_traits<decltype(Link)>::node_type;

} // namespace intrusive::detail

#endif // INTRUSIVE_LINK_TRAITS_H
