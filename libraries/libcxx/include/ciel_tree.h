#pragma once
#include <functional>
#include <initializer_list>
#include <utility>

namespace std::detail {
/* AVL rotations only relink nodes, preserving iterators and const keys. */
template<class K, class V, class Key, class Compare> class tree {
    struct node {
        node *parent, *child[2];
        unsigned height;
        V value;
    };
    node *root = nullptr;
    size_t used = 0;
    Compare less{};

    static unsigned height(node *n) { return n ? n->height : 0; }
    static void update(node *n)
    {
        unsigned a = height(n->child[0]), b = height(n->child[1]);
        n->height = 1 + (a > b ? a : b);
    }
    static node *edge(node *n, bool side)
    {
        while (n && n->child[side])
            n = n->child[side];
        return n;
    }
    void replace(node *old, node *next)
    {
        node *p = old->parent;
        if (!p)
            root = next;
        else
            p->child[p->child[1] == old] = next;
        if (next)
            next->parent = p;
    }
    node *rotate(node *n, bool side)
    {
        node *p = n->child[side];
        replace(n, p);
        n->child[side] = p->child[!side];
        if (n->child[side])
            n->child[side]->parent = n;
        p->child[!side] = n;
        n->parent = p;
        update(n);
        update(p);
        return p;
    }
    void balance(node *n)
    {
        while (n) {
            update(n);
            bool side = height(n->child[1]) > height(n->child[0]);
            node *p = n->child[side];
            if (height(p) > height(n->child[!side]) + 1) {
                if (height(p->child[!side]) > height(p->child[side]))
                    rotate(p, !side);
                n = rotate(n, side);
            }
            n = n->parent;
        }
    }
    node *lookup(const K &key, bool bound) const
    {
        node *candidate = nullptr;
        for (node *n = root; n;) {
            const K &k = Key{}(n->value);
            if (less(key, k)) {
                candidate = n;
                n = n->child[0];
            } else if (less(k, key))
                n = n->child[1];
            else
                return n;
        }
        return bound ? candidate : nullptr;
    }
    static void destroy(node *n)
    {
        if (n) {
            destroy(n->child[0]);
            destroy(n->child[1]);
            delete n;
        }
    }
public:
    using key_type = K;
    using value_type = V;
    using size_type = size_t;
    template<class U> class cursor {
        friend class tree;
        node *n;
        const tree *owner;
        cursor(node *n, const tree *owner) : n(n), owner(owner) {}
        void advance(bool side)
        {
            if (!n)
                n = edge(owner->root, !side);
            else if (n->child[side])
                n = edge(n->child[side], !side);
            else {
                while (n->parent && n == n->parent->child[side])
                    n = n->parent;
                n = n->parent;
            }
        }
    public:
        cursor() : n(nullptr), owner(nullptr) {}
        U &operator*() const { return n->value; }
        U *operator->() const { return &n->value; }
        cursor &operator++() { advance(true); return *this; }
        cursor &operator--() { advance(false); return *this; }
        cursor operator++(int) { auto c = *this; ++*this; return c; }
        cursor operator--(int) { auto c = *this; --*this; return c; }
        bool operator==(cursor rhs) const { return n == rhs.n; }
        bool operator!=(cursor rhs) const { return n != rhs.n; }
    };
    using iterator = cursor<V>;
    using const_iterator = cursor<const V>;
    tree() = default;
    tree(initializer_list<V> list) : tree() { for (const auto &v : list) insert(v); }
    tree(const tree &other) : tree()
    {
        less = other.less;
        for (const auto &v : other) insert(v);
    }
    tree(tree &&other) : tree() { swap(other); }
    tree &operator=(tree other) { swap(other); return *this; }
    ~tree() { clear(); }
    void clear() { destroy(root); root = nullptr; used = 0; }
    void swap(tree &other)
    {
        std::swap(less, other.less);
        std::swap(root, other.root);
        std::swap(used, other.used);
    }
    size_t size() const { return used; }
    bool empty() const { return !used; }
    iterator begin() { return {edge(root, false), this}; }
    const_iterator begin() const { return {edge(root, false), this}; }
    iterator end() { return {nullptr, this}; }
    const_iterator end() const { return {nullptr, this}; }
    iterator find(const K &key) { return {lookup(key, false), this}; }
    const_iterator find(const K &key) const { return {lookup(key, false), this}; }
    iterator lower_bound(const K &key) { return {lookup(key, true), this}; }
    const_iterator lower_bound(const K &key) const { return {lookup(key, true), this}; }
    size_t count(const K &key) const { return lookup(key, false) != nullptr; }
    pair<iterator, bool> insert(V value)
    {
        node **link = &root, *parent = nullptr;
        const K &key = Key{}(value);
        while (*link) {
            parent = *link;
            const K &k = Key{}(parent->value);
            bool right = less(k, key);
            if (!right && !less(key, k))
                return {{parent, this}, false};
            link = &parent->child[right];
        }
        node *n = new node{parent, {}, 1, std::move(value)};
        *link = n;
        used++;
        balance(parent);
        return {{n, this}, true};
    }
    template<class... Args> pair<iterator, bool> emplace(Args &&...args)
    {
        return insert(V(std::forward<Args>(args)...));
    }
    iterator erase(iterator pos)
    {
        node *n = pos.n, *p = n->parent;
        ++pos;
        if (!n->child[0] || !n->child[1])
            replace(n, n->child[!n->child[0]]);
        else {
            node *next = pos.n;
            if (next->parent != n) {
                p = next->parent;
                replace(next, next->child[1]);
                next->child[1] = n->child[1];
                next->child[1]->parent = next;
            } else
                p = next;
            replace(n, next);
            next->child[0] = n->child[0];
            next->child[0]->parent = next;
        }
        delete n;
        used--;
        balance(p);
        return pos;
    }
    size_t erase(const K &key)
    {
        auto pos = find(key);
        if (pos == end()) return 0;
        erase(pos);
        return 1;
    }
};
}
