#include "allocator.hpp"

namespace estra::detail
{
    constexpr usize pool_size = 1 << 16;
    constexpr usize alignment_bytes = 16;
    constexpr uptr window = 0x7FFF0000;
    constexpr uptr max_addr = ~static_cast<uptr>(0);

    static usize round_up(usize size, usize align)
    {
        if (size > max_addr - (align - 1))
            return 0;
        return (size + align - 1) & ~(align - 1);
    }

    static usize block_size(usize size)
    {
        return size ? round_up(size, alignment_bytes) : alignment_bytes;
    }

    static void *try_map(uptr at, usize size)
    {
        void *p = vm_alloc(reinterpret_cast<void *>(at), size, va_rwx);
        if (!p)
            return nullptr;
        if (reinterpret_cast<uptr>(p) == at)
            return p;
        vm_free(p, size);
        return nullptr;
    }

    static void *map_near(usize mapping_size, usize size, usize header, uptr lower_bound, uptr upper_bound,
                          uptr preferred)
    {
        const usize gran = os_granularity();
        if (upper_bound < header)
            return nullptr;

        const usize slack = mapping_size - size;
        const uptr raw_lo = lower_bound > slack ? lower_bound - slack : gran;
        const uptr map_lo = round_up(raw_lo, gran);
        uptr map_hi = upper_bound - header;
        if (map_hi > max_addr - (mapping_size - 1))
            map_hi = max_addr - (mapping_size - 1);
        map_hi &= ~(gran - 1);
        if (!map_lo || map_lo > map_hi)
            return nullptr;

        preferred &= ~(gran - 1);
        if (preferred < map_lo)
            preferred = map_lo;
        if (preferred > map_hi)
            preferred = map_hi;
        if (void *p = try_map(preferred, mapping_size))
            return p;

        uptr cursor = map_lo;
        while (cursor <= map_hi)
        {
            vm_region r;
            if (!vm_query(reinterpret_cast<void *>(cursor), r))
                break;
            if (r.base > cursor || cursor - r.base >= r.size)
                break;

            const usize remaining = r.size - (cursor - r.base);
            const uptr last = remaining - 1 > max_addr - cursor ? max_addr : cursor + remaining - 1;
            if (!r.allocated && remaining >= mapping_size)
            {
                uptr cand_hi = (last - (mapping_size - 1)) & ~(gran - 1);
                if (cand_hi > map_hi)
                    cand_hi = map_hi;
                if (cursor <= cand_hi)
                {
                    uptr cand = preferred;
                    if (cand < cursor)
                        cand = cursor;
                    if (cand > cand_hi)
                        cand = cand_hi;
                    if (cand != preferred)
                        if (void *p = try_map(cand, mapping_size))
                            return p;
                    if (cursor != cand && cursor != preferred)
                        if (void *p = try_map(cursor, mapping_size))
                            return p;
                    if (cand_hi != cand && cand_hi != cursor && cand_hi != preferred)
                        if (void *p = try_map(cand_hi, mapping_size))
                            return p;
                }
            }

            if (last >= map_hi)
                break;
            const uptr next = round_up(last + 1, gran);
            if (!next || next <= cursor)
                break;
            cursor = next;
        }
        return nullptr;
    }

    allocator &allocator::global()
    {
        static allocator a;
        return a;
    }

    u8 *allocator::allocate(usize size)
    {
        size = block_size(size);
        if (!size)
            return nullptr;
        scoped_lock lk(m_lock);
        return allocate_in_range(size, 0, max_addr - (size - 1), 0, false);
    }

    u8 *allocator::allocate_near(const uptr *desired, usize desired_count, usize size)
    {
        if (!desired_count)
            return allocate(size);
        if (!desired)
            return nullptr;
        size = block_size(size);
        if (!size)
            return nullptr;

        uptr lower_bound = 0;
        uptr upper_bound = max_addr;
        for (usize i = 0; i < desired_count; ++i)
        {
            const uptr d = desired[i];
            const uptr a = d > window ? d - window : 0;
            const uptr b = d > max_addr - window ? max_addr : d + window;
            if (a > lower_bound)
                lower_bound = a;
            if (b < upper_bound)
                upper_bound = b;
        }

        if (lower_bound > upper_bound || size - 1 > upper_bound - lower_bound ||
            lower_bound > max_addr - (alignment_bytes - 1))
            return nullptr;
        lower_bound = round_up(lower_bound, alignment_bytes);
        upper_bound -= size - 1;
        if (lower_bound > upper_bound)
            return nullptr;

        scoped_lock lk(m_lock);
        return allocate_in_range(size, lower_bound, upper_bound, desired[0], true);
    }

    u8 *allocator::allocate_in_range(usize size, uptr lower_bound, uptr upper_bound, uptr preferred,
                                     bool constrained)
    {
        for (pool *pl = m_pools; pl; pl = pl->next)
            if (u8 *p = take_block(pl, size, lower_bound, upper_bound))
                return p;

        pool *pl = new_pool(size, lower_bound, upper_bound, preferred, constrained);
        if (!pl)
            return nullptr;
        if (u8 *p = take_block(pl, size, lower_bound, upper_bound))
            return p;
        m_pools = pl->next;
        vm_free(pl, pl->size);
        return nullptr;
    }

    void allocator::free(u8 *p, usize size)
    {
        if (!p)
            return;
        size = block_size(size);
        const uptr addr = reinterpret_cast<uptr>(p);
        if (!size || (addr & (alignment_bytes - 1)))
            return;

        scoped_lock lk(m_lock);
        for (pool **owner = &m_pools; *owner; owner = &(*owner)->next)
        {
            pool *pl = *owner;
            const uptr base = reinterpret_cast<uptr>(pl);
            if (addr < base || addr - base >= pl->size)
                continue;
            const usize offset = addr - base;
            if (offset < header_size || size > pl->size - offset)
                return;

            free_block **it = &pl->free;
            free_block *prev = nullptr;
            while (*it && reinterpret_cast<uptr>(*it) < addr)
            {
                prev = *it;
                it = &(*it)->next;
            }

            free_block *next = *it;
            if (prev && prev->size > addr - reinterpret_cast<uptr>(prev))
                return;
            if (next && size > reinterpret_cast<uptr>(next) - addr)
                return;

            free_block *b;
            if (prev && prev->size == addr - reinterpret_cast<uptr>(prev))
            {
                prev->size += size;
                b = prev;
            }
            else
            {
                b = reinterpret_cast<free_block *>(p);
                b->size = size;
                b->next = next;
                *it = b;
            }

            if (next && b->size == reinterpret_cast<uptr>(next) - reinterpret_cast<uptr>(b))
            {
                b->size += next->size;
                b->next = next->next;
            }

            if (b->size != pl->size - header_size)
                return;

            if (pl->size > pool_size)
            {
                *owner = pl->next;
                vm_free(pl, pl->size);
                return;
            }

            for (pool **other = &m_pools; *other; other = &(*other)->next)
            {
                pool *old = *other;
                if (old == pl || !old->free || old->free->size != old->size - header_size)
                    continue;
                *other = old->next;
                vm_free(old, old->size);
                break;
            }
            return;
        }
    }

    u8 *allocator::take_block(pool *pl, usize size, uptr lower_bound, uptr upper_bound)
    {
        for (free_block **it = &pl->free; *it; it = &(*it)->next)
        {
            free_block *b = *it;
            const uptr base = reinterpret_cast<uptr>(b);
            const uptr start = base < lower_bound ? lower_bound : base;
            if (start > upper_bound)
                break;

            const usize prefix = start - base;
            if (prefix > b->size || size > b->size - prefix)
                continue;
            const usize suffix = b->size - prefix - size;
            free_block *next = b->next;
            if (suffix)
            {
                free_block *rest = reinterpret_cast<free_block *>(start + size);
                rest->size = suffix;
                rest->next = next;
                next = rest;
            }
            if (prefix)
            {
                b->size = prefix;
                b->next = next;
            }
            else
                *it = next;

            return reinterpret_cast<u8 *>(start);
        }
        return nullptr;
    }

    allocator::pool *allocator::new_pool(usize size, uptr lower_bound, uptr upper_bound, uptr preferred,
                                         bool constrained)
    {
        static_assert(sizeof(free_block) <= alignment_bytes);
        static_assert(header_size % alignment_bytes == 0);

        if (size > max_addr - header_size)
            return nullptr;
        const usize page = os_page_size();
        const usize minimum = round_up(size + header_size, page);
        if (!minimum)
            return nullptr;
        usize mapping_size = minimum > pool_size ? minimum : pool_size;

        void *p;
        if (!constrained)
            p = vm_alloc(nullptr, mapping_size, va_rwx);
        else
        {
            p = map_near(mapping_size, size, header_size, lower_bound, upper_bound, preferred);
            if (!p && minimum != mapping_size)
            {
                mapping_size = minimum;
                p = map_near(mapping_size, size, header_size, lower_bound, upper_bound, preferred);
            }
            if (!p)
            {
                const usize gran = os_granularity();
                if (size + header_size <= max_addr - (gran - 1))
                {
                    const usize expanded = round_up(size + header_size + gran - 1, page);
                    if (expanded && expanded != minimum && expanded != mapping_size && expanded != pool_size)
                    {
                        mapping_size = expanded;
                        p = map_near(mapping_size, size, header_size, lower_bound, upper_bound, preferred);
                    }
                }
            }
        }
        if (!p)
            return nullptr;
        if (reinterpret_cast<uptr>(p) & (alignment_bytes - 1))
        {
            vm_free(p, mapping_size);
            return nullptr;
        }

        pool *pl = static_cast<pool *>(p);
        pl->next = m_pools;
        pl->size = mapping_size;
        free_block *b = reinterpret_cast<free_block *>(static_cast<u8 *>(p) + header_size);
        b->size = mapping_size - header_size;
        b->next = nullptr;
        pl->free = b;
        m_pools = pl;
        return pl;
    }
}
