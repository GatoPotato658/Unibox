#pragma once

#include "os.hpp"

namespace estra::detail
{
    class allocator
    {
    public:
        static allocator &global( );

        u8  *allocate( usize size );
        u8  *allocate_near( const uptr *desired, usize desired_count, usize size );
        void free( u8 *p, usize size );

    private:
        struct free_block
        {
            free_block *next;
            usize       size;
        };

        struct pool
        {
            pool *next;
            u8   *data;
            usize size;
        };

        free_block *m_free{ };
        pool       *m_pools{ };
        spin_lock   m_lock;

        u8 *take_block( usize size );
        u8 *new_pool( const uptr *desired, usize desired_count, usize min_size );
    };
}
