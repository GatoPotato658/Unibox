#include <estra/estra.hpp>
#include "decoder.hpp"
#include "emitter.hpp"
#include "relocate.hpp"
#include "allocator.hpp"
#include "os.hpp"

#include "libc.hpp"

namespace estra
{
    struct mid_hook_impl
    {
        u8         *target;
        u8         *stub;
        usize       stub_size;
        u8          saved[32];
        usize       patch_size;
        u32         flags;
        mid_hook_fn handler;
        bool        enabled;
    };

    static void movdqu_store_x64( detail::emitter &e, int xmm )
    {
        e.u8v( 0xF3 );
        if ( xmm >= 8 ) e.u8v( 0x44 );
        e.u8v( 0x0F ); e.u8v( 0x7F );
        e.u8v( static_cast<u8>( 0x44 | ( ( xmm & 7 ) << 3 ) ) );
        e.u8v( 0x24 );
        e.u8v( static_cast<u8>( 8 + xmm * 16 ) );
    }

    static void movdqu_load_x64( detail::emitter &e, int xmm )
    {
        e.u8v( 0xF3 );
        if ( xmm >= 8 ) e.u8v( 0x44 );
        e.u8v( 0x0F ); e.u8v( 0x6F );
        e.u8v( static_cast<u8>( 0x44 | ( ( xmm & 7 ) << 3 ) ) );
        e.u8v( 0x24 );
        e.u8v( static_cast<u8>( 8 + xmm * 16 ) );
    }

#if ESTRA_ARCH_X64
    static void emit_ctx_save( detail::emitter &e, uptr target_next, uptr handler )
    {
        e.u8v( 0x9C );
        static const u8 pushes[] = { 0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57 };
        for ( u8 b : pushes ) e.u8v( b );
        for ( u8 r = 8; r < 16; ++r ) { e.u8v( 0x41 ); e.u8v( static_cast<u8>( 0x50 + ( r - 8 ) ) ); }
        e.u8v( 0x48 ); e.u8v( 0x81 ); e.u8v( 0xEC ); e.u32v( 0x108 );
        for ( int k = 0; k < 16; ++k ) movdqu_store_x64( e, k );
        e.u8v( 0x48 ); e.u8v( 0xB8 ); e.u64v( target_next );
        e.u8v( 0x48 ); e.u8v( 0x89 ); e.u8v( 0x04 ); e.u8v( 0x24 );
#if ESTRA_OS_WINDOWS
        e.u8v( 0x48 ); e.u8v( 0x8D ); e.u8v( 0x0C ); e.u8v( 0x24 );
#else
        e.u8v( 0x48 ); e.u8v( 0x8D ); e.u8v( 0x3C ); e.u8v( 0x24 );
#endif
        e.u8v( 0x4C ); e.u8v( 0x8B ); e.u8v( 0xD4 );
        e.u8v( 0x48 ); e.u8v( 0x83 ); e.u8v( 0xE4 ); e.u8v( 0xF0 );
        e.u8v( 0x48 ); e.u8v( 0x83 ); e.u8v( 0xEC ); e.u8v( 0x20 );
        e.u8v( 0x48 ); e.u8v( 0xB8 ); e.u64v( handler );
        e.u8v( 0xFF ); e.u8v( 0xD0 );
        e.u8v( 0x4C ); e.u8v( 0x89 ); e.u8v( 0xD4 );
    }

    static void emit_ctx_restore( detail::emitter &e )
    {
        for ( int k = 0; k < 16; ++k ) movdqu_load_x64( e, k );
        e.u8v( 0x48 ); e.u8v( 0x81 ); e.u8v( 0xC4 ); e.u32v( 0x108 );
        for ( u8 r = 15; r >= 8; --r ) { e.u8v( 0x41 ); e.u8v( static_cast<u8>( 0x58 + ( r - 8 ) ) ); }
        static const u8 pops[] = { 0x5F, 0x5E, 0x5D, 0x5B, 0x5A, 0x59, 0x58 };
        for ( u8 b : pops ) e.u8v( b );
        e.u8v( 0x9D );
    }
#else
    static void movdqu_store_x86( detail::emitter &e, int xmm )
    {
        e.u8v( 0xF3 ); e.u8v( 0x0F ); e.u8v( 0x7F );
        e.u8v( static_cast<u8>( 0x44 | ( xmm << 3 ) ) );
        e.u8v( 0x24 );
        e.u8v( static_cast<u8>( 4 + xmm * 16 ) );
    }

    static void movdqu_load_x86( detail::emitter &e, int xmm )
    {
        e.u8v( 0xF3 ); e.u8v( 0x0F ); e.u8v( 0x6F );
        e.u8v( static_cast<u8>( 0x44 | ( xmm << 3 ) ) );
        e.u8v( 0x24 );
        e.u8v( static_cast<u8>( 4 + xmm * 16 ) );
    }

    static void emit_ctx_save( detail::emitter &e, uptr target_next, uptr handler )
    {
        e.u8v( 0x9C );
        e.u8v( 0x60 );
        e.u8v( 0x81 ); e.u8v( 0xEC ); e.u32v( 0x84 );
        e.u8v( 0xC7 ); e.u8v( 0x04 ); e.u8v( 0x24 ); e.u32v( static_cast<u32>( target_next ) );
        for ( int k = 0; k < 8; ++k ) movdqu_store_x86( e, k );
        e.u8v( 0x8D ); e.u8v( 0x04 ); e.u8v( 0x24 );
        e.u8v( 0x50 );
        e.u8v( 0xB8 ); e.u32v( static_cast<u32>( handler ) );
        e.u8v( 0xFF ); e.u8v( 0xD0 );
        e.u8v( 0x83 ); e.u8v( 0xC4 ); e.u8v( 0x04 );
    }

    static void emit_ctx_restore( detail::emitter &e )
    {
        for ( int k = 0; k < 8; ++k ) movdqu_load_x86( e, k );
        e.u8v( 0x81 ); e.u8v( 0xC4 ); e.u32v( 0x84 );
        e.u8v( 0x61 );
        e.u8v( 0x9D );
    }
#endif

    static constexpr usize mid_stub_cap = 512;

    mid_hook mid_hook::create( void *target, mid_hook_fn handler, u32 flags, error *err )
    {
        mid_hook h;
        const auto fail = [&]( error e ) { if ( err ) *err = e; h.m_error = e; return static_cast<mid_hook&&>( h ); };

        if ( !target || !handler ) return fail( error::invalid_argument );

        u8 *t = static_cast<u8 *>( target );
        usize stolen = 0;
        detail::decoded ix;
        detail::decoded boundary[32];
        usize nb = 0;

        while ( stolen < 5 )
        {
            if ( !detail::decode( t + stolen, 15, ESTRA_ARCH_X64 != 0, ix ) )
                return fail( error::decode_failed );
            if ( nb >= 32 ) return fail( error::decode_failed );
            boundary[nb++] = ix;
            stolen += ix.length;
        }
        if ( stolen > sizeof( ((mid_hook_impl *)nullptr)->saved ) )
            return fail( error::not_enough_space );

        uptr desired[1] = { reinterpret_cast<uptr>( t ) };
        u8 *stub = detail::allocator::global( ).allocate_near( desired, 1, mid_stub_cap );
        if ( !stub ) return fail( error::allocation_failed );

        detail::emitter e( stub, mid_stub_cap );
        emit_ctx_save( e, reinterpret_cast<uptr>( t ) + stolen, reinterpret_cast<uptr>( handler ) );
        emit_ctx_restore( e );

        usize emitted = 0;
        if ( !detail::build_trampoline( e.ptr( ), mid_stub_cap - e.size( ), t, stolen,
                                        boundary, nb, nullptr, nullptr, emitted ) )
        {
            detail::allocator::global( ).free( stub, mid_stub_cap );
            return fail( error::unsupported_instruction );
        }
        e = detail::emitter( e.ptr( ) + emitted, mid_stub_cap - e.size( ) - emitted );
        e.jmp_rel32( reinterpret_cast<uptr>( t ) + stolen );
        detail::icache_flush( stub, static_cast<usize>( e.ptr( ) - stub ) );

        mid_hook_impl *impl = reinterpret_cast<mid_hook_impl *>(
            detail::allocator::global( ).allocate( sizeof( mid_hook_impl ) ) );
        if ( !impl )
        {
            detail::allocator::global( ).free( stub, mid_stub_cap );
            return fail( error::allocation_failed );
        }

        impl->target = t;
        impl->stub = stub;
        impl->stub_size = mid_stub_cap;
        impl->patch_size = stolen;
        impl->flags = flags;
        impl->handler = handler;
        impl->enabled = false;
        detail::memcpy( impl->saved, t, stolen );
        h.m_impl = impl;
        h.m_error = error::ok;

        if ( !( flags & flag_start_disabled ) && !h.enable( ) )
        {
            if ( err ) *err = h.m_error;
            return h;
        }
        if ( err ) *err = error::ok;
        return h;
    }

    bool mid_hook::enable( )
    {
        mid_hook_impl *im = static_cast<mid_hook_impl *>( m_impl );
        if ( !im ) return false;
        if ( im->enabled ) return true;

        const auto apply = [&]( )
        {
            u32 old_acc = 0;
            if ( !detail::vm_protect( im->target, im->patch_size, detail::va_rwx, &old_acc ) ) return false;
            detail::emitter e( im->target, im->patch_size );
            e.jmp_rel32( reinterpret_cast<uptr>( im->stub ) );
            e.nop( im->patch_size - e.size( ) );
            detail::vm_protect( im->target, im->patch_size, old_acc, nullptr );
            detail::icache_flush( im->target, im->patch_size );
            return true;
        };

        bool done;
        if ( im->flags & flag_no_freeze ) done = apply( );
        else { detail::freeze_guard freeze; done = apply( ); }
        if ( !done ) { m_error = error::protection_failed; return false; }
        im->enabled = true;
        return true;
    }

    bool mid_hook::disable( )
    {
        mid_hook_impl *im = static_cast<mid_hook_impl *>( m_impl );
        if ( !im ) return false;
        if ( !im->enabled ) return true;

        const auto restore = [&]( )
        {
            u32 old_acc = 0;
            if ( !detail::vm_protect( im->target, im->patch_size, detail::va_rwx, &old_acc ) ) return false;
            detail::memcpy( im->target, im->saved, im->patch_size );
            detail::vm_protect( im->target, im->patch_size, old_acc, nullptr );
            detail::icache_flush( im->target, im->patch_size );
            return true;
        };

        bool done;
        if ( im->flags & flag_no_freeze ) done = restore( );
        else { detail::freeze_guard freeze; done = restore( ); }
        if ( !done ) { m_error = error::protection_failed; return false; }
        im->enabled = false;
        return true;
    }

    void mid_hook::reset( )
    {
        disable( );
        mid_hook_impl *im = static_cast<mid_hook_impl *>( m_impl );
        if ( im )
        {
            detail::allocator::global( ).free( im->stub, im->stub_size );
            detail::allocator::global( ).free( reinterpret_cast<u8 *>( im ), sizeof( mid_hook_impl ) );
            m_impl = nullptr;
        }
    }

    bool mid_hook::enabled( ) const
    {
        const mid_hook_impl *im = static_cast<const mid_hook_impl *>( m_impl );
        return im && im->enabled;
    }

    mid_hook::mid_hook( mid_hook &&o ) noexcept : m_impl( o.m_impl ), m_error( o.m_error )
    {
        o.m_impl = nullptr;
    }

    mid_hook &mid_hook::operator=( mid_hook &&o ) noexcept
    {
        if ( this != &o )
        {
            reset( );
            m_impl = o.m_impl;
            m_error = o.m_error;
            o.m_impl = nullptr;
        }
        return *this;
    }

    mid_hook::~mid_hook( )
    {
        reset( );
    }
}
