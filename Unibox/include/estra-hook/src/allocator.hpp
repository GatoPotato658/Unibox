#pragma once

#include "os.hpp"

namespace estra::detail
{
    class allocator
    {
    public:
        static allocator &global();

        u8 *allocate(usize size);
        u8 *allocate_near(const uptr *desired, usize desired_count, usize size);
        void free(u8 *p, usize size);

    private:
        struct free_block
        {
            free_block *next;
            usize size;
        };

        struct pool
        {
            pool *next;
            free_block *free;
            usize size;
        };

        static constexpr usize header_size = (sizeof(pool) + 15) & ~static_cast<usize>(15);

        pool *m_pools{};
        spin_lock m_lock;

        u8 *take_block(pool *pl, usize size, uptr lo, uptr hi);
        u8 *allocate_in_range(usize size, uptr lo, uptr hi, uptr preferred, bool constrained);
        pool *new_pool(usize size, uptr lo, uptr hi, uptr preferred, bool constrained);
    };
}
