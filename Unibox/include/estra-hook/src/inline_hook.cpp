#include <estra/estra.hpp>
#include "relocate.hpp"
#include "emitter.hpp"
#include "allocator.hpp"
#include "os.hpp"

#include "libc.hpp"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace estra
{
#if ESTRA_ARCH_X64
    constexpr usize jmp_size = 14;
    constexpr usize rel_jmp_size = 5;
    constexpr usize tramp_cap = 256;
#else
    constexpr usize jmp_size = 5;
    constexpr usize tramp_cap = 128;
#endif

    static detail::spin_lock g_list_lock;
    static detail::spin_lock g_patch_lock;
    static inline_hook      *g_head;

    static u8 *follow_existing_hook( u8 *p )
    {
        for ( int depth = 0; depth < 16; ++depth )
        {
            if ( p[0] == 0xE9 ) { p += 5 + *reinterpret_cast<const i32 *>( p + 1 ); continue; }
            if ( p[0] == 0xEB ) { p += 2 + *reinterpret_cast<const i8 *>( p + 1 ); continue; }
            if ( p[0] == 0xFF && p[1] == 0x25 )
            {
#if ESTRA_ARCH_X64
                p = *reinterpret_cast<u8 *const *>( p + 6 );
#else
                p = *reinterpret_cast<u8 *const *>( static_cast<uptr>( *reinterpret_cast<const u32 *>( p + 2 ) ) );
#endif
                continue;
            }
#if ESTRA_ARCH_X64
            if ( p[0] == 0xFF && p[1] == 0x24 && p[2] == 0x25 )
            {
                p = *reinterpret_cast<u8 *const *>( static_cast<uptr>( static_cast<u32>( *reinterpret_cast<const i32 *>( p + 3 ) ) ) );
                continue;
            }
            if ( p[0] == 0x48 && p[1] == 0xB8 && p[10] == 0xFF && p[11] == 0xE0 )
            {
                p = *reinterpret_cast<u8 *const *>( p + 2 );
                continue;
            }
#else
            if ( p[0] == 0xB8 && p[5] == 0xFF && p[6] == 0xE0 )
            {
                p = reinterpret_cast<u8 *>( static_cast<uptr>( *reinterpret_cast<const u32 *>( p + 1 ) ) );
                continue;
            }
#endif
            if ( p[0] == 0x68 && p[5] == 0xC3 )
            {
                p = reinterpret_cast<u8 *>( static_cast<uptr>( *reinterpret_cast<const u32 *>( p + 1 ) ) );
                continue;
            }
            break;
        }
        return p;
    }

    void inline_hook::link( )
    {
        detail::scoped_lock lk( g_list_lock );
        m_next = g_head;
        m_prev = nullptr;
        if ( g_head ) g_head->m_prev = this;
        g_head = this;
    }

    void inline_hook::unlink( )
    {
        detail::scoped_lock lk( g_list_lock );
        if ( m_prev ) m_prev->m_next = m_next;
        else if ( g_head == this ) g_head = m_next;
        if ( m_next ) m_next->m_prev = m_prev;
        m_next = m_prev = nullptr;
    }

    inline_hook::inline_hook( inline_hook &&o ) noexcept
    {
        *this = static_cast<inline_hook &&>( o );
    }

    inline_hook &inline_hook::operator=( inline_hook &&o ) noexcept
    {
        if ( this != &o )
        {
            reset( );
            m_target = o.m_target;
            m_destination = o.m_destination;
            m_trampoline = o.m_trampoline;
            m_trampoline_size = o.m_trampoline_size;
            m_patch_size = o.m_patch_size;
            m_enabled = o.m_enabled;
            m_abs_jump = o.m_abs_jump;
            m_error = o.m_error;
            m_flags = o.m_flags;
            detail::memcpy( m_original, o.m_original, sizeof( m_original ) );
            detail::memcpy( m_boundary_map, o.m_boundary_map, sizeof( m_boundary_map ) );
            detail::memcpy( m_boundary_len, o.m_boundary_len, sizeof( m_boundary_len ) );
            m_boundary_count = o.m_boundary_count;

            if ( o.m_next || o.m_prev || g_head == &o )
            {
                detail::scoped_lock lk( g_list_lock );
                m_next = o.m_next;
                m_prev = o.m_prev;
                if ( m_prev ) m_prev->m_next = this;
                else if ( g_head == &o ) g_head = this;
                if ( m_next ) m_next->m_prev = this;
                o.m_next = o.m_prev = nullptr;
            }
            o.m_target = nullptr;
            o.m_trampoline = nullptr;
            o.m_enabled = false;
        }
        return *this;
    }

    inline_hook::~inline_hook( )
    {
        reset( );
    }

    inline_hook inline_hook::create( void *target, void *destination, u32 flags, error *err )
    {
        inline_hook h;
        h.m_target = static_cast<u8 *>( target );
        h.m_destination = static_cast<u8 *>( destination );
        h.m_flags = flags;

        if ( !target || !destination )
        {
            h.m_error = error::invalid_argument;
            h.m_target = nullptr;
            if ( err ) *err = h.m_error;
            return h;
        }

        h.link( );

        if ( !h.build( ) )
        {
            if ( err ) *err = h.m_error;
            h.unlink( );
            h.m_target = nullptr;
            return h;
        }

        if ( flags & flag_start_disabled )
        {
            if ( err ) *err = error::ok;
            return h;
        }

        if ( !h.enable( ) )
        {
            if ( err ) *err = h.m_error;
            h.unlink( );
            h.m_target = nullptr;
            return h;
        }

        if ( err ) *err = error::ok;
        return h;
    }

    bool inline_hook::build( )
    {
        if ( m_trampoline ) return true;
        if ( !m_target || !m_destination ) { m_error = error::invalid_argument; return false; }

        if ( !( m_flags & flag_no_follow ) )
            m_target = follow_existing_hook( m_target );

#if ESTRA_ARCH_X64
        const i64 rel = detail::rel_delta( m_target + 5, m_destination );
        const bool use_rel = detail::fits_rel32( rel );
        const usize need = use_rel ? rel_jmp_size : jmp_size;
        m_abs_jump = !use_rel;
#else
        const usize need = jmp_size;
        m_abs_jump = false;
#endif

        detail::decoded ix;
        usize stolen = 0;
        detail::decoded boundary[32];
        usize nb = 0;

        while ( stolen < need )
        {
            if ( !detail::decode( m_target + stolen, 15, ESTRA_ARCH_X64 != 0, ix ) )
            {
                m_error = error::decode_failed;
                return false;
            }
            if ( nb >= 32 ) { m_error = error::decode_failed; return false; }
            boundary[nb++] = ix;
            stolen += ix.length;
        }

        if ( !m_trampoline )
        {
            uptr desired[1] = { reinterpret_cast<uptr>( m_target ) };
            m_trampoline = detail::allocator::global( ).allocate_near( desired, 1, tramp_cap );
            if ( !m_trampoline )
            {
                m_error = error::allocation_failed;
                return false;
            }
            m_trampoline_size = tramp_cap;
        }

        u8  bs[32];
        uptr bd[32];
        usize emitted = 0;
        bool ok = detail::build_trampoline( m_trampoline, tramp_cap, m_target, stolen,
                                            boundary, nb, bs, bd, emitted );

        if ( ok && stolen > sizeof( m_original ) ) ok = false;

        if ( ok )
        {
            detail::emitter out( m_trampoline + emitted, tramp_cap - emitted );
            const uptr ret_target = reinterpret_cast<uptr>( m_target ) + stolen;
#if ESTRA_ARCH_X64
            const i64 rd = static_cast<i64>( ret_target ) - static_cast<i64>( reinterpret_cast<uptr>( out.ptr( ) ) + 5 );
            if ( detail::fits_rel32( rd ) ) out.jmp_rel32( ret_target );
            else out.jmp_abs( ret_target );
#else
            out.jmp_rel32( ret_target );
#endif
            detail::icache_flush( m_trampoline, emitted + out.size( ) );
        }

        if ( !ok )
        {
            detail::allocator::global( ).free( m_trampoline, m_trampoline_size );
            m_trampoline = nullptr;
            m_error = error::unsupported_instruction;
            return false;
        }

        m_patch_size = stolen;
        m_boundary_count = static_cast<u8>( nb );
        for ( usize i = 0; i < nb; ++i )
        {
            m_boundary_map[i] = static_cast<u8>( bd[i] - reinterpret_cast<uptr>( m_trampoline ) );
            m_boundary_len[i] = static_cast<u8>( boundary[i].length );
        }
        detail::memcpy( m_original, m_target, stolen );
        m_error = error::ok;
        return true;
    }

    bool inline_hook::enable( )
    {
        if ( m_enabled ) return true;
        if ( !m_target || !m_destination ) { m_error = error::invalid_argument; return false; }
        if ( !m_trampoline && !build( ) ) return false;

        const usize stolen = m_patch_size;

        const auto apply_patch = [&]( )
        {
            detail::scoped_lock patch_lk( g_patch_lock );
            u32 old_acc = 0;
            if ( !detail::vm_protect( m_target, stolen, detail::va_rwx, &old_acc ) ) return false;

            u8 *w = m_target;
            detail::emitter e( w, stolen );
#if ESTRA_ARCH_X64
            if ( m_abs_jump ) e.jmp_abs( reinterpret_cast<uptr>( m_destination ) );
            else e.jmp_rel32( reinterpret_cast<uptr>( m_destination ) );
#else
            e.jmp_rel32( reinterpret_cast<uptr>( m_destination ) );
#endif
            e.nop( stolen - e.size( ) );

            detail::vm_protect( m_target, stolen, old_acc, nullptr );
            detail::icache_flush( m_target, stolen );
            return true;
        };

        bool patched = false;
        if ( m_flags & flag_no_freeze )
        {
            patched = apply_patch( );
        }
        else
        {
            detail::freeze_guard freeze;
            detail::freeze_guard::ip_fixup fix[32];
            usize fn = 0;
            usize off2 = 0;
            for ( usize i = 0; i < m_boundary_count; ++i )
            {
                fix[fn].from = reinterpret_cast<uptr>( m_target ) + off2;
                fix[fn].to = reinterpret_cast<uptr>( m_trampoline ) + m_boundary_map[i];
                ++fn;
                off2 += m_boundary_len[i];
            }
            freeze.fixup_ip( m_target, stolen, fix, fn );
            patched = apply_patch( );
        }

        if ( !patched )
        {
            m_error = error::protection_failed;
            return false;
        }

        m_enabled = true;
        m_error = error::ok;
        return true;
    }

    bool inline_hook::disable( )
    {
        if ( !m_enabled ) return true;
        if ( !m_target ) return false;

        const auto restore = [&]( )
        {
            detail::scoped_lock patch_lk( g_patch_lock );
            u32 old_acc = 0;
            if ( !detail::vm_protect( m_target, m_patch_size, detail::va_rwx, &old_acc ) ) return false;
            detail::memcpy( m_target, m_original, m_patch_size );
            detail::vm_protect( m_target, m_patch_size, old_acc, nullptr );
            detail::icache_flush( m_target, m_patch_size );
            return true;
        };

        bool done;
        if ( m_flags & flag_no_freeze )
            done = restore( );
        else
        {
            detail::freeze_guard freeze;
            done = restore( );
        }

        if ( !done )
        {
            m_error = error::protection_failed;
            return false;
        }

        m_enabled = false;
        return true;
    }

    void inline_hook::reset( )
    {
        disable( );
        if ( m_trampoline )
        {
            detail::allocator::global( ).free( m_trampoline, m_trampoline_size );
            m_trampoline = nullptr;
        }
        unlink( );
        m_target = nullptr;
        m_enabled = false;
    }

    const u8 *inline_hook::original_bytes( usize *count ) const
    {
        if ( count ) *count = m_patch_size;
        return m_original;
    }

    inline_hook *inline_hook::registered_head( )
    {
        return g_head;
    }

    struct batch_state
    {
        inline_hook  **items;
        volatile long  next;
        long           count;
        volatile long  succeeded;
        bool           enabling;
    };
    static batch_state g_batch;

    static long batch_inc( volatile long *v )
    {
#if defined(_WIN32)
        return InterlockedIncrement( v );
#else
        return __sync_add_and_fetch( v, 1 );
#endif
    }

    void inline_hook::batch_pull( )
    {
        for ( ;; )
        {
            const long i = batch_inc( &g_batch.next ) - 1;
            if ( i >= g_batch.count ) break;
            inline_hook *h = g_batch.items[i];
            const bool ok = g_batch.enabling ? h->enable( ) : h->disable( );
            if ( ok ) batch_inc( &g_batch.succeeded );
        }
    }

    usize inline_hook::batch_all( bool enabling )
    {
        detail::scoped_lock lk( g_list_lock );

        inline_hook *items[1024];
        usize total = 0;
        for ( ;; )
        {
            usize n = 0;
            for ( inline_hook *h = g_head; h && n < 1024; h = h->m_next )
                if ( h->enabled( ) != enabling )
                    items[n++] = h;
            if ( !n ) return total;

            g_batch.items = items;
            g_batch.next = 0;
            g_batch.count = static_cast<long>( n );
            g_batch.succeeded = 0;
            g_batch.enabling = enabling;

            detail::freeze_set_batch( &inline_hook::batch_pull );
            {
                detail::freeze_guard freeze;
                batch_pull( );
            }
            detail::freeze_clear_batch( );
            total += static_cast<usize>( g_batch.succeeded );
        }
    }

    usize inline_hook::disable_all( )
    {
        return batch_all( false );
    }

    usize inline_hook::enable_all( )
    {
        return batch_all( true );
    }

    void inline_hook::reset_all( )
    {
        while ( g_head )
            g_head->reset( );
    }
}
