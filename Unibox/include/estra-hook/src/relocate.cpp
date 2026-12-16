#include "relocate.hpp"

#include "libc.hpp"

namespace estra::detail
{
    bool relocate_insn(const u8 *src, const decoded &ix, emitter &out, uptr src_addr, uptr dst_addr,
                       const reloc_range &rr)
    {
        if (!src || !ix.ok() || ix.length > 15 || !out.ok())
            return false;
        const uptr insn_src = src_addr;

        if (ix.rip_rel())
        {
            if (ix.disp_size != 4 || ix.disp_off + 4 > ix.length || !fits_rel32(ix.disp) ||
                out.remaining() < ix.length)
                return false;
            const uptr old_dst = insn_src + ix.length + static_cast<uptr>(ix.disp);
            const uptr insn_end = dst_addr + out.size() + ix.length;
            const uptr distance = old_dst >= insn_end ? old_dst - insn_end : insn_end - old_dst;
            if (distance > (old_dst >= insn_end ? 2147483647u : 2147483648u))
                return false;
            const i64 new_disp =
                old_dst >= insn_end ? static_cast<i64>(distance) : -static_cast<i64>(distance);
            out.bytes(src, ix.length);
            if (!out.ok())
                return false;
            u8 *disp_field = out.ptr() - ix.length + ix.disp_off;
            u32 nd = static_cast<u32>(new_disp);
            detail::memcpy(disp_field, &nd, 4);
            return true;
        }

        if (ix.rel_imm())
        {
            if ((ix.imm_size != 1 && ix.imm_size != 2 && ix.imm_size != 4) ||
                ix.imm_off + ix.imm_size > ix.length || !fits_rel32(ix.imm) ||
                (ix.imm_size == 1 && (ix.imm < -128 || ix.imm > 127)) ||
                (ix.imm_size == 2 && (ix.imm < -32768 || ix.imm > 32767)))
                return false;
#if !defined(_M_X64) && !defined(__x86_64__)
            if (ix.imm_size == 2)
                return false;
#endif
            bool map_ok = true;
            const uptr old_target =
                remap_target(rr, insn_src + static_cast<uptr>(ix.branch_target()), map_ok);
            if (!map_ok)
                return false;
            const uptr insn_dst = dst_addr + out.size();

            if (ix.opcode == 0xE8)
            {
                if (ix.imm == 0)
                    return false;
#if defined(_M_X64) || defined(__x86_64__)
                const i64 d = static_cast<i64>(old_target) - static_cast<i64>(insn_dst + 5);
                if (fits_rel32(d))
                {
                    out.u8v(0xE8);
                    out.u32v(static_cast<u32>(d));
                }
                else
                {
                    if (out.remaining() < 16)
                        return false;
                    out.u8v(0xFF);
                    out.u8v(0x15);
                    out.u32v(2);
                    out.u8v(0xEB);
                    out.u8v(8);
                    out.u64v(old_target);
                }
#else
                const i64 d = static_cast<i64>(old_target) - static_cast<i64>(insn_dst + 5);
                if (!fits_rel32(d))
                    return false;
                out.u8v(0xE8);
                out.u32v(static_cast<u32>(d));
#endif
                return out.ok();
            }

            if (ix.opcode == 0xE9 || ix.opcode == 0xEB)
            {
                const i64 d = static_cast<i64>(old_target) - static_cast<i64>(insn_dst + 5);
                if (fits_rel32(d))
                {
                    out.u8v(0xE9);
                    out.u32v(static_cast<u32>(d));
                }
                else
                {
#if defined(_M_X64) || defined(__x86_64__)
                    out.jmp_abs(old_target);
#else
                    return false;
#endif
                }
                return out.ok();
            }

            if (ix.cond())
            {
                const u8 cc = ix.opcode & 0x0F;
                const i64 d = static_cast<i64>(old_target) - static_cast<i64>(insn_dst + 6);
                if (fits_rel32(d))
                {
                    out.u8v(0x0F);
                    out.u8v(static_cast<u8>(0x80 | cc));
                    out.u32v(static_cast<u32>(d));
                }
                else
                {
#if defined(_M_X64) || defined(__x86_64__)
                    bool ok2 = true;
                    const uptr next_target = remap_target(rr, insn_src + ix.length, ok2);
                    if (!ok2)
                        return false;
                    out.u8v(static_cast<u8>(0x70 | cc));
                    out.u8v(14);
                    out.jmp_abs(next_target);
                    out.jmp_abs(old_target);
#else
                    return false;
#endif
                }
                return out.ok();
            }

            if (ix.loop())
            {
                if (ix.imm_size != 1 || ix.imm_off + 1 != ix.length)
                    return false;
                bool ok2 = true;
                const uptr next_target = remap_target(rr, insn_src + ix.length, ok2);
                if (!ok2)
                    return false;
#if defined(_M_X64) || defined(__x86_64__)
                if (out.remaining() < ix.length + 28u)
                    return false;
                out.bytes(src, ix.length);
                if (!out.ok())
                    return false;
                u8 *rel_field = out.ptr() - 1;
                out.jmp_abs(next_target);
                out.jmp_abs(old_target);
                *rel_field = 14;
#else
                if (out.remaining() < ix.length + 10u)
                    return false;
                out.bytes(src, ix.length);
                if (!out.ok())
                    return false;
                u8 *rel_field = out.ptr() - 1;
                out.u8v(0xE9);
                const uptr next_dst = next_target;
                out.u32v(static_cast<u32>(static_cast<i64>(next_dst) -
                                          static_cast<i64>(insn_dst + ix.length + 5)));
                const uptr jmp2_at = insn_dst + out.size();
                out.u8v(0xE9);
                out.u32v(static_cast<u32>(static_cast<i64>(old_target) - static_cast<i64>(jmp2_at + 5)));
                *rel_field = 5;
#endif
                return out.ok();
            }
            return false;
        }

        out.bytes(src, ix.length);
        return out.ok();
    }

    bool build_trampoline(u8 *dst, usize cap, const u8 *src, usize src_len, const decoded *insns,
                          usize insn_count, u8 *src_offs, uptr *dst_addrs, usize &emitted)
    {
        emitted = 0;
        if (!dst || !src || !insns || !cap || !src_len || !insn_count || insn_count > 32)
            return false;
        u8 offs[32];
        usize off = 0;
        for (usize i = 0; i < insn_count; ++i)
        {
            if (!insns[i].ok() || insns[i].length > 15 || off > 255 || insns[i].length > src_len - off)
                return false;
            offs[i] = static_cast<u8>(off);
            off += insns[i].length;
        }
        if (off != src_len)
            return false;

        uptr cur[32];
        off = 0;
        for (usize i = 0; i < insn_count; ++i)
        {
            cur[i] = reinterpret_cast<uptr>(dst) + off;
            off += insns[i].length;
        }

        for (int iter = 0; iter < 16; ++iter)
        {
            reloc_range rr{reinterpret_cast<uptr>(src), src_len, offs, cur, insn_count};

            emitter e(dst, cap);
            uptr next_pos[32];
            bool ok = true;
            usize pos = 0;

            for (usize i = 0; i < insn_count; ++i)
            {
                next_pos[i] = reinterpret_cast<uptr>(e.ptr());
                if (!relocate_insn(src + pos, insns[i], e, reinterpret_cast<uptr>(src) + pos,
                                   reinterpret_cast<uptr>(dst), rr))
                {
                    ok = false;
                    break;
                }
                pos += insns[i].length;
            }
            if (!ok)
                return false;

            bool same = true;
            for (usize i = 0; i < insn_count; ++i)
                if (next_pos[i] != cur[i])
                {
                    same = false;
                    break;
                }

            detail::memcpy(cur, next_pos, insn_count * sizeof(uptr));
            if (same)
            {
                emitted = e.size();
                if (src_offs)
                    detail::memcpy(src_offs, offs, insn_count);
                if (dst_addrs)
                    detail::memcpy(dst_addrs, cur, insn_count * sizeof(uptr));
                return true;
            }
        }
        return false;
    }
}
