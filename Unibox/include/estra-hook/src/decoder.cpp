#include "decoder.hpp"

namespace estra::detail
{
    enum tt : u8
    {
        t_none = 0,
        t_m,
        t_mi,
        t_mz,
        t_mbi,
        t_mbz,
        t_i,
        t_z,
        t_b,
        t_d,
        t_j,
        t_o,
        t_e16,
        t_e,
        t_p,
        t_err,
    };

    static constexpr u8 t0[256] = {
        // 0     1     2     3     4     5     6     7
        t_m,  t_m,  t_m,  t_m,  t_i,  t_z,  t_none,t_none, // 00
        t_m,  t_m,  t_m,  t_m,  t_i,  t_z,  t_none,t_none, // 08
        t_m,  t_m,  t_m,  t_m,  t_i,  t_z,  t_none,t_none, // 10
        t_m,  t_m,  t_m,  t_m,  t_i,  t_z,  t_none,t_none, // 18
        t_m,  t_m,  t_m,  t_m,  t_i,  t_z,  t_none,t_none, // 20
        t_m,  t_m,  t_m,  t_m,  t_i,  t_z,  t_none,t_none, // 28
        t_m,  t_m,  t_m,  t_m,  t_i,  t_z,  t_none,t_none, // 30
        t_m,  t_m,  t_m,  t_m,  t_i,  t_z,  t_none,t_none, // 38
        t_none,t_none,t_none,t_none,t_none,t_none,t_none,t_none, // 40
        t_none,t_none,t_none,t_none,t_none,t_none,t_none,t_none, // 48
        t_none,t_none,t_none,t_none,t_none,t_none,t_none,t_none, // 50
        t_none,t_none,t_none,t_none,t_none,t_none,t_none,t_none, // 58
        t_none,t_none,t_m,  t_m,  t_none,t_none,t_none,t_none,   // 60
        t_z,  t_mz, t_i,  t_mi, t_none,t_none,t_none,t_none,     // 68
        t_d,  t_d,  t_d,  t_d,  t_d,  t_d,  t_d,  t_d,           // 70
        t_d,  t_d,  t_d,  t_d,  t_d,  t_d,  t_d,  t_d,           // 78
        t_mi, t_mz, t_mi, t_mi, t_m,  t_m,  t_m,  t_m,           // 80
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,           // 88
        t_none,t_none,t_none,t_none,t_none,t_none,t_none,t_none, // 90
        t_none,t_none,t_err,t_none,t_none,t_none,t_none,t_none,  // 98
        t_o,  t_o,  t_o,  t_o,  t_none,t_none,t_none,t_none,     // A0
        t_i,  t_z,  t_none,t_none,t_none,t_none,t_none,t_none,   // A8
        t_i,  t_i,  t_i,  t_i,  t_i,  t_i,  t_i,  t_i,           // B0
        t_b,  t_b,  t_b,  t_b,  t_b,  t_b,  t_b,  t_b,           // B8
        t_mi, t_mi, t_e16,t_none,t_m,  t_m,  t_mi, t_mz,         // C0
        t_e,  t_none,t_e16,t_none,t_none,t_i,  t_none,t_none,    // C8
        t_m,  t_m,  t_m,  t_m,  t_i,  t_i,  t_none,t_none,       // D0
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,           // D8
        t_d,  t_d,  t_d,  t_d,  t_i,  t_i,  t_i,  t_i,           // E0
        t_j,  t_j,  t_p,  t_d,  t_none,t_none,t_none,t_none,     // E8
        t_none,t_none,t_none,t_none,t_none,t_none,t_mbi,t_mbz,   // F0
        t_none,t_none,t_none,t_none,t_none,t_none,t_m,  t_m,     // F8
    };

    static constexpr u8 t0f[256] = {
        t_m,  t_m,  t_m,  t_m,  t_err,t_none,t_none,t_none,   // 00
        t_none,t_none,t_err,t_none,t_err,t_m,  t_none,t_mi,   // 08  (0F 0F = 3dnow: modrm+imm8)
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 10
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 18
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_err,      // 20
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 28
        t_none,t_none,t_none,t_none,t_none,t_none,t_err,t_none, // 30
        t_err,t_err,t_err,t_err,t_err,t_err,t_err,t_err,      // 38 (38,3A are escapes handled earlier)
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 40
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 48
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 50
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 58
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 60
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 68
        t_mi, t_mi, t_mi, t_mi, t_m,  t_m,  t_m,  t_none,     // 70 (77=EMMS/VZERO*)
        t_m,  t_m,  t_err,t_err,t_m,  t_m,  t_m,  t_m,        // 78
        t_j,  t_j,  t_j,  t_j,  t_j,  t_j,  t_j,  t_j,        // 80
        t_j,  t_j,  t_j,  t_j,  t_j,  t_j,  t_j,  t_j,        // 88
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 90
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // 98
        t_none,t_none,t_none,t_m,  t_mi, t_m,  t_err,t_err,   // A0
        t_none,t_none,t_none,t_m,  t_mi, t_m,  t_m,  t_m,     // A8
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // B0
        t_m,  t_m,  t_mi, t_m,  t_m,  t_m,  t_m,  t_m,        // B8
        t_m,  t_m,  t_mi, t_m,  t_mi, t_mi, t_mi, t_m,        // C0
        t_none,t_none,t_none,t_none,t_none,t_none,t_none,t_none, // C8
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // D0
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // D8
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // E0
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // E8
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // F0
        t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,  t_m,        // F8
    };

    static constexpr u8 t0f38[256] = {
        t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m, t_m
    };

    static constexpr u8 inv64[] = {
        0x06, 0x07, 0x0E, 0x16, 0x17, 0x1E, 0x1F, 0x27, 0x2F, 0x37, 0x3F,
        0x60, 0x61, 0x82, 0x9A, 0xCE, 0xD4, 0xD5, 0xD6, 0xEA,
    };

    static bool invalid_in_64( u8 op )
    {
        for ( u8 b : inv64 )
            if ( b == op ) return true;
        return false;
    }

    static i64 sext( u64 v, u8 bytes )
    {
        switch ( bytes )
        {
        case 1: return static_cast<i8>( v );
        case 2: return static_cast<i16>( v );
        case 4: return static_cast<i32>( v );
        default: return static_cast<i64>( v );
        }
    }

    static u64 rd( const u8 *p, u8 n )
    {
        u64 v = 0;
        for ( u8 i = 0; i < n; ++i ) v |= static_cast<u64>( p[i] ) << ( i * 8 );
        return v;
    }

    static bool is_prefix( u8 b )
    {
        switch ( b )
        {
        case 0xF0: case 0xF2: case 0xF3:
        case 0x2E: case 0x36: case 0x3E: case 0x26: case 0x64: case 0x65:
        case 0x66: case 0x67:
            return true;
        default: return false;
        }
    }

    static u8 immz_size( bool mode64, bool osz )
    {
        if ( mode64 ) return osz ? 2 : 4;
        return osz ? 2 : 4;
    }

    bool decode( const u8 *code, usize avail, bool mode64, decoded &o )
    {
        o = { };
        if ( !code || !avail ) { o.flags = ix_error; return false; }

        usize i = 0;
        u8 map = 0;
        bool vex = false, f2 = false, f3 = false;

        for ( ;; )
        {
            if ( i >= avail ) { o.flags = ix_error; return false; }
            const u8 b = code[i];
            if ( !is_prefix( b ) ) break;
            if ( b == 0x66 ) o.flags |= ix_opsize;
            else if ( b == 0x67 ) o.flags |= ix_addrsize;
            else if ( b == 0xF2 ) f2 = true;
            else if ( b == 0xF3 ) f3 = true;
            ++i;
        }

        if ( mode64 && i < avail && ( code[i] & 0xF0 ) == 0x40 )
        {
            if ( code[i] & 0x08 ) o.flags |= ix_rexw;
            ++i;
            for ( ;; )
            {
                if ( i >= avail ) { o.flags = ix_error; return false; }
                const u8 b = code[i];
                if ( !is_prefix( b ) ) break;
                if ( b == 0x66 ) o.flags |= ix_opsize;
                else if ( b == 0x67 ) o.flags |= ix_addrsize;
                else if ( b == 0xF2 ) f2 = true;
                else if ( b == 0xF3 ) f3 = true;
                ++i;
            }
        }

        if ( i >= avail ) { o.flags = ix_error; return false; }

        u8 op = code[i];
        bool xop = false;

        const bool vex_lead = op == 0xC4 || op == 0xC5 || op == 0x62 || op == 0x8F;
        const bool vex_ok = mode64
            ? vex_lead
            : vex_lead && i + 1 < avail && ( code[i + 1] & 0xC0 ) == 0xC0 &&
              ( op != 0x8F || ( code[i + 1] & 0x1F ) >= 8 );

        if ( vex_ok )
        {
            if ( op == 0xC5 )
            {
                if ( i + 2 > avail ) { o.flags = ix_error; return false; }
                i += 2;
                map = 1;
            }
            else
            {
                const usize n = op == 0x62 ? 4 : 3;
                if ( i + n > avail ) { o.flags = ix_error; return false; }
                if ( op == 0x62 && ( code[i + 1] & 0x0C ) != 0 ) { o.flags = ix_error; return false; }
                const u8 m = op == 0x62 ? code[i + 1] & 3 : code[i + 1] & 0x1F;
                if ( op == 0x8F )
                {
                    if ( m < 8 || m > 10 ) { o.flags = ix_error; return false; }
                    map = static_cast<u8>( 4 + ( m - 8 ) );
                    xop = true;
                }
                else
                {
                    if ( m < 1 || m > 3 ) { o.flags = ix_error; return false; }
                    map = m;
                }
                i += n;
            }
            vex = true;
            if ( i >= avail ) { o.flags = ix_error; return false; }
            op = code[i];
            ++i;
        }
        else if ( op == 0x0F )
        {
            ++i;
            if ( i >= avail ) { o.flags = ix_error; return false; }
            op = code[i];
            if ( op == 0x38 ) { map = 2; ++i; }
            else if ( op == 0x3A ) { map = 3; ++i; }
            else map = 1;
            if ( map != 1 )
            {
                if ( i >= avail ) { o.flags = ix_error; return false; }
                op = code[i];
            }
            ++i;
        }
        else
        {
            ++i;
        }

        u8 t;
        if ( map == 0 )
        {
            if ( mode64 && invalid_in_64( op ) ) { o.flags = ix_error; o.length = static_cast<u8>( i ); return false; }
            t = t0[op];
        }
        else if ( map == 1 ) t = t0f[op];
        else if ( map == 2 ) t = t0f38[op];
        else if ( map == 3 ) t = t_mi;
        else t = xop && map == 6 ? t_mi : t_m;

        if ( vex && map == 1 && op == 0x77 ) t = t_none;
        if ( t == t_err ) { o.flags = ix_error; o.length = static_cast<u8>( i ); return false; }

        const bool osz = ( o.flags & ix_opsize ) != 0;

        bool need_modrm = false;
        u8 imm_size = 0;
        bool special_f6f7 = false, imm16_8 = false, ret16 = false;

        switch ( t )
        {
        case t_m:   need_modrm = true; break;
        case t_mi:  need_modrm = true; imm_size = 1; break;
        case t_mz:  need_modrm = true; imm_size = immz_size( mode64, osz ); break;
        case t_mbi: need_modrm = true; special_f6f7 = true; break;
        case t_mbz: need_modrm = true; special_f6f7 = true; break;
        case t_i:   imm_size = 1; break;
        case t_z:   imm_size = immz_size( mode64, osz ); break;
        case t_b:   imm_size = ( o.flags & ix_rexw ) ? 8 : 4; break;
        case t_d:   imm_size = 1; o.flags |= ix_rel_imm | ix_branch; break;
        case t_j:   imm_size = mode64 ? 4 : ( osz ? 2 : 4 ); o.flags |= ix_rel_imm | ix_branch; break;
        case t_o:
            imm_size = mode64 ? ( osz ? 4 : 8 ) : ( osz ? 2 : 4 );
            o.flags |= ix_moffs;
            break;
        case t_e16: imm_size = 2; ret16 = true; break;
        case t_e:   imm16_8 = true; break;
        case t_p:
            if ( mode64 ) { o.flags = ix_error; return false; }
            imm_size = 2 + ( osz ? 2 : 4 );
            break;
        default: break;
        }

        if ( map == 1 )
        {
            if ( op >= 0x80 && op <= 0x8F ) o.flags |= ix_cond;
        }
        else if ( map == 0 )
        {
            if ( op >= 0x70 && op <= 0x7F ) o.flags |= ix_cond;
            if ( op >= 0xE0 && op <= 0xE3 ) o.flags |= ix_loop;
            if ( op == 0xEB ) o.flags |= ix_jmp;
            if ( op == 0xE8 ) o.flags |= ix_call;
            if ( op == 0xE9 ) o.flags |= ix_jmp;
            if ( op == 0xC3 || op == 0xC2 || op == 0xCA || op == 0xCB || op == 0xCF ) o.flags |= ix_ret;
        }

        u8 disp_off = 0, disp_size = 0;

        if ( need_modrm )
        {
            if ( i >= avail ) { o.flags = ix_error; return false; }
            o.modrm_off = static_cast<u8>( i );
            const u8 m = code[i++];
            o.modrm = m;
            o.flags |= ix_modrm;

            const u8 mod = m >> 6;
            const u8 rm  = m & 7;

            if ( mod != 3 )
            {
                bool sib = false;
                if ( rm == 4 )
                {
                    sib = true;
                    if ( i >= avail ) { o.flags = ix_error; return false; }
                    const u8 sb = code[i++];
                    if ( mod == 0 && ( sb & 7 ) == 5 )
                    {
                        disp_off = static_cast<u8>( i );
                        disp_size = 4; i += 4;
                    }
                }
                if ( !sib && mod == 0 && rm == 5 )
                {
                    disp_off = static_cast<u8>( i );
                    disp_size = 4; i += 4;
                    if ( mode64 ) o.flags |= ix_rip_rel;
                }
                else if ( mod == 1 && disp_size == 0 ) { disp_off = static_cast<u8>( i ); disp_size = 1; ++i; }
                else if ( mod == 2 && disp_size == 0 ) { disp_off = static_cast<u8>( i ); disp_size = 4; i += 4; }
            }

            if ( map == 0 && op == 0xFF )
            {
                const u8 reg = ( m >> 3 ) & 7;
                if ( reg == 2 || reg == 3 ) o.flags |= ix_call;
                if ( reg == 4 || reg == 5 ) o.flags |= ix_jmp;
            }

            if ( special_f6f7 )
            {
                const u8 reg = ( m >> 3 ) & 7;
                if ( reg == 0 || reg == 1 )
                    imm_size = ( t == t_mbi ) ? 1 : immz_size( mode64, osz );
            }

            if ( map == 1 && op == 0x78 && ( f2 || f3 ) )
            {
                imm16_8 = true;
            }
        }

        if ( disp_size )
        {
            if ( i > avail ) { o.flags = ix_error; return false; }
            o.disp_off = disp_off;
            o.disp_size = disp_size;
            o.disp = sext( rd( code + disp_off, disp_size ), disp_size );
        }

        if ( imm16_8 )
        {
            if ( i + 3 > avail ) { o.flags = ix_error; return false; }
            o.imm_off = static_cast<u8>( i );
            o.imm_size = 2;
            o.imm = sext( rd( code + i, 2 ), 2 );
            o.imm2_off = static_cast<u8>( i + 2 );
            o.imm2_size = 1;
            o.imm2 = code[i + 2];
            o.flags |= ix_imm2;
            i += 3;
        }
        else if ( imm_size )
        {
            if ( i + imm_size > avail ) { o.flags = ix_error; return false; }
            o.imm_off = static_cast<u8>( i );
            o.imm_size = imm_size;
            o.imm = sext( rd( code + i, imm_size ), imm_size );
            i += imm_size;
        }

        if ( ret16 ) o.flags |= ix_ret;

        if ( i > 15 ) { o.flags = ix_error; return false; }
        if ( i > avail ) { o.flags = ix_error; return false; }

        o.length = static_cast<u8>( i );
        o.map = map;
        o.opcode = op;
        return true;
    }
}
