#pragma once

namespace estra::detail
{
    using u8  = unsigned char;
    using u16 = unsigned short;
    using u32 = unsigned int;
    using u64 = unsigned long long;
    using i8  = signed char;
    using i16 = signed short;
    using i32 = signed int;
    using i64 = long long;
    using usize = decltype( sizeof( 0 ) );
    using uptr  = usize;

    enum ix_flag : u16
    {
        ix_none      = 0,
        ix_modrm     = 1u << 0,
        ix_rip_rel   = 1u << 1,
        ix_rel_imm   = 1u << 2,
        ix_branch    = 1u << 3,
        ix_cond      = 1u << 4,
        ix_call      = 1u << 5,
        ix_jmp       = 1u << 6,
        ix_ret       = 1u << 7,
        ix_loop      = 1u << 8,
        ix_moffs     = 1u << 9,
        ix_opsize    = 1u << 10,
        ix_addrsize  = 1u << 11,
        ix_rexw      = 1u << 12,
        ix_error     = 1u << 13,
        ix_imm2      = 1u << 14,
    };

    struct decoded
    {
        u8   length;
        u8   map;
        u8   opcode;
        u8   modrm;
        u8   modrm_off;
        u8   disp_off;
        u8   disp_size;
        u8   imm_off;
        u8   imm_size;
        u8   imm2_off;
        u8   imm2_size;
        u16  flags;
        i64  disp;
        i64  imm;
        i64  imm2;

        bool ok( )        const { return ( flags & ix_error ) == 0 && length != 0; }
        bool rip_rel( )   const { return ( flags & ix_rip_rel ) != 0; }
        bool rel_imm( )   const { return ( flags & ix_rel_imm ) != 0; }
        bool branch( )    const { return ( flags & ix_branch ) != 0; }
        bool call( )      const { return ( flags & ix_call ) != 0; }
        bool cond( )      const { return ( flags & ix_cond ) != 0; }
        bool jmp( )       const { return ( flags & ix_jmp ) != 0; }
        bool ret( )       const { return ( flags & ix_ret ) != 0; }
        bool loop( )      const { return ( flags & ix_loop ) != 0; }
        bool has_modrm( ) const { return ( flags & ix_modrm ) != 0; }
        bool moffs( )     const { return ( flags & ix_moffs ) != 0; }
        bool opsize( )    const { return ( flags & ix_opsize ) != 0; }
        bool addrsize( )  const { return ( flags & ix_addrsize ) != 0; }

        i64 branch_target( ) const { return static_cast<i64>( length ) + imm; }
        i64 rip_target( )    const { return static_cast<i64>( length ) + disp; }
    };

    bool decode( const u8 *code, usize avail, bool mode64, decoded &out );
}
