#ifndef INTRUSIVE_NODE_REF_H
#define INTRUSIVE_NODE_REF_H

namespace intrusive {

// Non-assignable proxy reference to a list node, implicitly convertible to Node&. Allows
// in-place access through an explicit Node& type while preventing whole-node assignment,
// swapping, and generic auto& bindings that would overwrite intrusive links.
template <typename Node>
class node_ref {
public:
    // Refers to *node, which must not be null.
    constexpr explicit node_ref(Node* node) noexcept
        : node_(node)
    {
    }

    // Copies the reference to the same node; assignment is deleted.
    constexpr node_ref(const node_ref& other) noexcept = default;
    node_ref& operator=(const node_ref& other) = delete;

    // Converts to a reference to the underlying node.
    constexpr operator Node&() const noexcept { return *node_; }

    // Returns the underlying node's address; never null.
    constexpr Node* get() const noexcept { return node_; }

private:
    // The node referred to; never null.
    Node* node_;
};

} // namespace intrusive

#endif // INTRUSIVE_NODE_REF_H
