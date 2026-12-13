#include "relocate.hpp"

#include "libc.hpp"

namespace estra::detail
{
    bool relocate_insn( const u8 *src, const decoded &ix, emitter &out,
                        uptr src_addr, uptr dst_addr, const reloc_range &rr )
    {
        const uptr insn_src = src_addr;

        if ( ix.rip_rel( ) )
        {
            const uptr old_dst = insn_src + ix.length + static_cast<uptr>( ix.disp );
            out.bytes( src, ix.length );
            u8 *disp_field = out.ptr( ) - ix.length + ix.disp_off;
            const i64 new_disp = static_cast<i64>( old_dst ) - ( static_cast<i64>( dst_addr + out.size( ) ) );
            if ( !fits_rel32( new_disp ) ) return false;
            u32 nd = static_cast<u32>( new_disp );
            detail::memcpy( disp_field, &nd, 4 );
            return true;
        }

        if ( ix.rel_imm( ) )
        {
            bool map_ok = true;
            const uptr old_target = remap_target( rr, insn_src + static_cast<uptr>( ix.branch_target( ) ), map_ok );
            if ( !map_ok ) return false;
            const uptr insn_dst = dst_addr + out.size( );

            if ( ix.opcode == 0xE8 )
            {
                if ( ix.imm == 0 ) return false;
#if defined(_M_X64) || defined(__x86_64__)
                const i64 d = static_cast<i64>( old_target ) - static_cast<i64>( insn_dst + 5 );
                if ( fits_rel32( d ) )
                {
                    out.u8v( 0xE8 );
                    out.u32v( static_cast<u32>( d ) );
                }
                else
                {
                    out.u8v( 0xFF ); out.u8v( 0x15 ); out.u32v( 0 );
                    out.u64v( old_target );
                }
#else
                const i64 d = static_cast<i64>( old_target ) - static_cast<i64>( insn_dst + 5 );
                if ( !fits_rel32( d ) ) return false;
                out.u8v( 0xE8 );
                out.u32v( static_cast<u32>( d ) );
#endif
                return true;
            }

            if ( ix.opcode == 0xE9 || ix.opcode == 0xEB )
            {
                const i64 d = static_cast<i64>( old_target ) - static_cast<i64>( insn_dst + 5 );
                if ( fits_rel32( d ) )
                {
                    out.u8v( 0xE9 );
                    out.u32v( static_cast<u32>( d ) );
                }
                else
                {
#if defined(_M_X64) || defined(__x86_64__)
                    out.jmp_abs( old_target );
#else
                    return false;
#endif
                }
                return true;
            }

            if ( ix.cond( ) )
            {
                bool ok2 = true;
                const uptr next_target = remap_target( rr, insn_src + ix.length, ok2 );
                if ( !ok2 ) return false;
                const u8 cc = ix.opcode & 0x0F;
                const i64 d = static_cast<i64>( old_target ) - static_cast<i64>( insn_dst + 6 );
                if ( fits_rel32( d ) )
                {
                    out.u8v( 0x0F );
                    out.u8v( static_cast<u8>( 0x80 | cc ) );
                    out.u32v( static_cast<u32>( d ) );
                }
                else
                {
#if defined(_M_X64) || defined(__x86_64__)
                    out.u8v( static_cast<u8>( 0x70 | cc ) );
                    out.u8v( 14 );
                    out.jmp_abs( next_target );
                    out.jmp_abs( old_target );
#else
                    return false;
#endif
                }
                return true;
            }

            if ( ix.loop( ) )
            {
                bool ok2 = true;
                const uptr next_target = remap_target( rr, insn_src + ix.length, ok2 );
                if ( !ok2 ) return false;
#if defined(_M_X64) || defined(__x86_64__)
                out.bytes( src, ix.length );
                u8 *rel_field = out.ptr( ) - 1;
                out.jmp_abs( next_target );
                out.jmp_abs( old_target );
                *rel_field = 14;
#else
                out.bytes( src, ix.length );
                u8 *rel_field = out.ptr( ) - 1;
                out.u8v( 0xE9 );
                const uptr next_dst = next_target;
                out.u32v( static_cast<u32>( static_cast<i64>( next_dst ) - static_cast<i64>( insn_dst + ix.length + 5 ) ) );
                const uptr jmp2_at = insn_dst + out.size( );
                out.u8v( 0xE9 );
                out.u32v( static_cast<u32>( static_cast<i64>( old_target ) - static_cast<i64>( jmp2_at + 5 ) ) );
                *rel_field = 5;
#endif
                return true;
            }
        }

        out.bytes( src, ix.length );
        return true;
    }

    bool build_trampoline( u8 *dst, usize cap, const u8 *src, usize src_len,
                           const decoded *insns, usize insn_count,
                           u8 *src_offs, uptr *dst_addrs, usize &emitted )
    {
        u8 offs[32];
        usize off = 0;
        for ( usize i = 0; i < insn_count; ++i )
        {
            offs[i] = static_cast<u8>( off );
            off += insns[i].length;
        }

        uptr cur[32];
        off = 0;
        for ( usize i = 0; i < insn_count; ++i )
        {
            cur[i] = reinterpret_cast<uptr>( dst ) + off;
            off += insns[i].length;
        }

        for ( int iter = 0; iter < 16; ++iter )
        {
            reloc_range rr{
                reinterpret_cast<uptr>( src ), src_len,
                offs, cur, insn_count
            };

            emitter e( dst, cap );
            uptr next_pos[32];
            bool ok = true;
            usize pos = 0;

            for ( usize i = 0; i < insn_count; ++i )
            {
                next_pos[i] = reinterpret_cast<uptr>( e.ptr( ) );
                if ( !relocate_insn( src + pos, insns[i], e,
                                     reinterpret_cast<uptr>( src ) + pos,
                                     reinterpret_cast<uptr>( dst ), rr ) )
                {
                    ok = false;
                    break;
                }
                pos += insns[i].length;
            }
            if ( !ok ) return false;

            bool same = true;
            for ( usize i = 0; i < insn_count; ++i )
                if ( next_pos[i] != cur[i] ) { same = false; break; }

            detail::memcpy( cur, next_pos, insn_count * sizeof( uptr ) );
            if ( same )
            {
                emitted = e.size( );
                if ( src_offs ) detail::memcpy( src_offs, offs, insn_count );
                if ( dst_addrs ) detail::memcpy( dst_addrs, cur, insn_count * sizeof( uptr ) );
                return true;
            }
        }
        return false;
    }
}
