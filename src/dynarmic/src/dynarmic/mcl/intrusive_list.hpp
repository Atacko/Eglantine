// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Copyright 2022 merryhime
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <iterator>
#include <memory>
#include <type_traits>
#include "common/assert.h"

namespace mcl {

template<typename T>
class intrusive_list;
template<typename T>
class intrusive_list_iterator;

template<typename T>
class intrusive_list_node {
public:
    bool is_sentinel() const
    {
        return is_sentinel_;
    }

protected:
    intrusive_list_node* next = nullptr;
    intrusive_list_node* prev = nullptr;
    bool is_sentinel_ = false;

    friend class intrusive_list<T>;
    friend class intrusive_list_iterator<T>;
    friend class intrusive_list_iterator<const T>;
};

template<typename T>
class intrusive_list_sentinel final : public intrusive_list_node<T> {
    using intrusive_list_node<T>::next;
    using intrusive_list_node<T>::prev;
    using intrusive_list_node<T>::is_sentinel_;

public:
    intrusive_list_sentinel()
    {
        next = this;
        prev = this;
        is_sentinel_ = true;
    }
};

template<typename T>
class intrusive_list_iterator {
public:
    using iterator_category = std::bidirectional_iterator_tag;
    using difference_type = std::ptrdiff_t;
    using value_type = T;
    using pointer = value_type*;
    using const_pointer = const value_type*;
    using reference = value_type&;
    using const_reference = const value_type&;

    using node_type = std::conditional_t<std::is_const<value_type>::value,
                                         const intrusive_list_node<std::remove_const_t<value_type>>,
                                         intrusive_list_node<value_type>>;
    using node_pointer = node_type*;
    using node_reference = node_type&;

    intrusive_list_iterator() = default;
    intrusive_list_iterator(const intrusive_list_iterator& other) = default;
    intrusive_list_iterator& operator=(const intrusive_list_iterator& other) = default;

    explicit intrusive_list_iterator(node_pointer list_node)
        : node(list_node) {}
    explicit intrusive_list_iterator(pointer data)
        : node(data) {}
    explicit intrusive_list_iterator(reference data)
        : node(&data) {}

    intrusive_list_iterator& operator++()
    {
        node = node->next;
        return *this;
    }
    intrusive_list_iterator& operator--()
    {
        node = node->prev;
        return *this;
    }
    intrusive_list_iterator operator++(int)
    {
        intrusive_list_iterator it(*this);
        ++*this;
        return it;
    }
    intrusive_list_iterator operator--(int)
    {
        intrusive_list_iterator it(*this);
        --*this;
        return it;
    }

    bool operator==(const intrusive_list_iterator& other) const
    {
        return node == other.node;
    }
    bool operator!=(const intrusive_list_iterator& other) const
    {
        return !operator==(other);
    }

    reference operator*() const
    {
        DEBUG_ASSERT(!node->is_sentinel());
        return static_cast<reference>(*node);
    }
    pointer operator->() const
    {
        return std::addressof(operator*());
    }

    node_pointer AsNodePointer() const
    {
        return node;
    }

private:
    friend class intrusive_list<T>;
    node_pointer node = nullptr;
};

template<typename T>
class intrusive_list {
public:
    using difference_type = std::ptrdiff_t;
    using size_type = std::size_t;
    using value_type = T;
    using pointer = value_type*;
    using const_pointer = const value_type*;
    using reference = value_type&;
    using const_reference = const value_type&;
    using iterator = intrusive_list_iterator<value_type>;
    using const_iterator = intrusive_list_iterator<const value_type>;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    iterator insert(iterator location, pointer new_node)
    {
        return insert_before(location, new_node);
    }

    iterator insert_before(iterator location, pointer new_node)
    {
        auto existing_node = location.AsNodePointer();

        new_node->next = existing_node;
        new_node->prev = existing_node->prev;
        existing_node->prev->next = new_node;
        existing_node->prev = new_node;

        return iterator(new_node);
    }

    iterator insert_after(iterator position, pointer new_node)
    {
        if (empty())
            return insert(begin(), new_node);

        return insert(++position, new_node);
    }

    void push_front(pointer node)
    {
        insert(begin(), node);
    }

    void push_back(pointer node)
    {
        insert(end(), node);
    }

    void pop_front()
    {
        DEBUG_ASSERT(!empty());
        erase(begin());
    }

    void pop_back()
    {
        DEBUG_ASSERT(!empty());
        erase(--end());
    }

    pointer remove(iterator& it)
    {
        DEBUG_ASSERT(it != end());

        pointer node = &*it++;

        node->prev->next = node->next;
        node->next->prev = node->prev;
#if !defined(NDEBUG)
        node->next = nullptr;
        node->prev = nullptr;
#endif

        return node;
    }

    pointer remove(const iterator& it)
    {
        iterator copy = it;
        return remove(copy);
    }

    pointer remove(pointer node)
    {
        return remove(iterator(node));
    }

    pointer remove(reference node)
    {
        return remove(iterator(node));
    }

    bool empty() const
    {
        return root->next == root.get();
    }

    size_type size() const
    {
        return static_cast<size_type>(std::distance(begin(), end()));
    }

    reference front()
    {
        DEBUG_ASSERT(!empty());
        return *begin();
    }

    const_reference front() const
    {
        DEBUG_ASSERT(!empty());
        return *begin();
    }

    reference back()
    {
        DEBUG_ASSERT(!empty());
        return *--end();
    }

    const_reference back() const
    {
        DEBUG_ASSERT(!empty());
        return *--end();
    }

    iterator begin() { return iterator(root->next); }
    const_iterator begin() const { return const_iterator(root->next); }
    const_iterator cbegin() const { return begin(); }

    iterator end() { return iterator(root.get()); }
    const_iterator end() const { return const_iterator(root.get()); }
    const_iterator cend() const { return end(); }

    reverse_iterator rbegin() { return reverse_iterator(end()); }
    const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
    const_reverse_iterator crbegin() const { return rbegin(); }

    reverse_iterator rend() { return reverse_iterator(begin()); }
    const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }
    const_reverse_iterator crend() const { return rend(); }

    iterator erase(iterator it)
    {
        remove(it);
        return it;
    }

    iterator erase(pointer node)
    {
        return erase(iterator(node));
    }

    iterator erase(reference node)
    {
        return erase(iterator(node));
    }

    void swap(intrusive_list& other) noexcept
    {
        root.swap(other.root);
    }

private:
    std::shared_ptr<intrusive_list_node<T>> root = std::make_shared<intrusive_list_sentinel<T>>();
};

template<typename T>
void swap(intrusive_list<T>& lhs, intrusive_list<T>& rhs) noexcept
{
    lhs.swap(rhs);
}

}
