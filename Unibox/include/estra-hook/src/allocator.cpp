#include "allocator.hpp"

namespace estra::detail
{
    constexpr usize pool_size = 1 << 16;
    constexpr usize align_sz  = 16;
    constexpr i64   window    = 0x7FFF0000LL;

    allocator &allocator::global( )
    {
        static allocator a;
        return a;
    }

    u8 *allocator::allocate( usize size )
    {
        scoped_lock lk( m_lock );
        if ( u8 *p = take_block( size ) ) return p;
        if ( new_pool( nullptr, 0, size ) )
            return take_block( size );
        return nullptr;
    }

    u8 *allocator::allocate_near( const uptr *desired, usize desired_count, usize size )
    {
        scoped_lock lk( m_lock );
        if ( u8 *p = take_block( size ) )
        {
            bool near_ok = true;
            for ( usize i = 0; i < desired_count; ++i )
            {
                const i64 d = static_cast<i64>( reinterpret_cast<uptr>( p ) ) - static_cast<i64>( desired[i] );
                if ( d < -window || d > window ) { near_ok = false; break; }
            }
            if ( near_ok ) return p;
            free_block *b = reinterpret_cast<free_block *>( p );
            b->size = size;
            b->next = m_free;
            m_free = b;
        }
        if ( new_pool( desired, desired_count, size ) )
            return take_block( size );
        return nullptr;
    }

    void allocator::free( u8 *p, usize size )
    {
        scoped_lock lk( m_lock );
        free_block *b = reinterpret_cast<free_block *>( p );
        b->size = size;
        b->next = m_free;
        m_free = b;
    }

    u8 *allocator::take_block( usize size )
    {
        size = ( size + align_sz - 1 ) & ~( align_sz - 1 );
        if ( size < sizeof( free_block ) ) size = sizeof( free_block );

        free_block **it = &m_free;
        while ( *it )
        {
            free_block *b = *it;
            if ( b->size >= size )
            {
                *it = b->next;
                if ( b->size >= size + sizeof( free_block ) + align_sz )
                {
                    free_block *rest = reinterpret_cast<free_block *>( reinterpret_cast<u8 *>( b ) + size );
                    rest->size = b->size - size;
                    rest->next = m_free;
                    m_free = rest;
                }
                return reinterpret_cast<u8 *>( b );
            }
            it = &b->next;
        }
        return nullptr;
    }

    static bool try_map( uptr at, usize size )
    {
        void *p = vm_alloc( reinterpret_cast<void *>( at ), size, va_rwx );
        return p != nullptr;
    }

    u8 *allocator::new_pool( const uptr *desired, usize desired_count, usize min_size )
    {
        const usize sz = pool_size > min_size ? pool_size : ( min_size + os_page_size( ) - 1 ) & ~( os_page_size( ) - 1 );

        if ( desired_count == 0 )
        {
            void *p = vm_alloc( nullptr, sz, va_rwx );
            if ( !p ) return nullptr;
            pool *pl = static_cast<pool *>( p );
            pl->next = m_pools;
            pl->data = static_cast<u8 *>( p ) + sizeof( pool );
            pl->size = sz - sizeof( pool );
            m_pools = pl;

            free_block *b = reinterpret_cast<free_block *>( pl->data );
            b->size = pl->size;
            b->next = m_free;
            m_free = b;
            return static_cast<u8 *>( p );
        }

        i64 lo = static_cast<i64>( desired[0] ) - window;
        i64 hi = static_cast<i64>( desired[0] ) + window;
        for ( usize i = 1; i < desired_count; ++i )
        {
            const i64 d = static_cast<i64>( desired[i] );
            if ( d - window > lo ) lo = d - window;
            if ( d + window < hi ) hi = d + window;
        }
        if ( hi - lo < static_cast<i64>( sz ) ) return nullptr;
        if ( lo < static_cast<i64>( os_granularity( ) ) ) lo = os_granularity( );

        uptr cursor = static_cast<uptr>( lo );
        const uptr limit = static_cast<uptr>( hi );

        while ( cursor < limit )
        {
            vm_region r;
            if ( !vm_query( reinterpret_cast<void *>( cursor ), r ) ) break;

            if ( r.allocated )
            {
                const uptr end = r.base + r.size;
                if ( end <= cursor ) break;
                cursor = end;
                continue;
            }

            const uptr free_lo = r.base > cursor ? r.base : cursor;
            uptr free_hi = r.base + r.size;
            if ( free_hi > limit ) free_hi = limit;

            const uptr gran = os_granularity( );
            const uptr cand_lo = ( free_lo + gran - 1 ) & ~( gran - 1 );
            if ( cand_lo + sz > free_hi )
            {
                const uptr end = r.base + r.size;
                if ( end <= cursor ) break;
                cursor = end;
                continue;
            }
            const uptr cand_hi = ( free_hi - sz ) & ~( gran - 1 );

            uptr cands[8];
            usize nc = 0;
            for ( usize d = 0; d < desired_count && nc < 6; ++d )
            {
                uptr c = desired[d] & ~( gran - 1 );
                if ( c < cand_lo ) c = cand_lo;
                if ( c > cand_hi ) c = cand_hi;
                cands[nc++] = c;
            }
            cands[nc++] = cand_lo;
            cands[nc++] = cand_hi;

            for ( usize c = 0; c < nc; ++c )
            {
                if ( try_map( cands[c], sz ) )
                {
                    void *p = reinterpret_cast<void *>( cands[c] );
                    pool *pl = static_cast<pool *>( p );
                    pl->next = m_pools;
                    pl->data = static_cast<u8 *>( p ) + sizeof( pool );
                    pl->size = sz - sizeof( pool );
                    m_pools = pl;

                    free_block *b = reinterpret_cast<free_block *>( pl->data );
                    b->size = pl->size;
                    b->next = m_free;
                    m_free = b;
                    return static_cast<u8 *>( p );
                }
            }

            const uptr end = r.base + r.size;
            if ( end <= cursor ) break;
            cursor = end;
        }
        return nullptr;
    }
}
