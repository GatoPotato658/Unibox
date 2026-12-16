#pragma once

#include "decoder.hpp"
#include "emitter.hpp"

namespace estra::detail
{
    struct reloc_range
    {
        uptr src_base;
        usize src_len;
        const u8 *src_offs;
        const uptr *dst_addrs;
        usize count;
    };

    bool relocate_insn(const u8 *src, const decoded &ix, emitter &out, uptr src_addr, uptr dst_addr,
                       const reloc_range &rr);

    bool build_trampoline(u8 *dst, usize cap, const u8 *src, usize src_len, const decoded *insns,
                          usize insn_count, u8 *src_offs, uptr *dst_addrs, usize &emitted);

    inline uptr remap_target(const reloc_range &rr, uptr old_target, bool &ok)
    {
        if (old_target >= rr.src_base && old_target - rr.src_base < rr.src_len)
        {
            if (!rr.src_offs || !rr.dst_addrs || rr.count > 32)
            {
                ok = false;
                return 0;
            }
            const usize delta = old_target - rr.src_base;
            for (usize i = 0; i < rr.count; ++i)
                if (rr.src_offs[i] == delta)
                    return rr.dst_addrs[i];
            ok = false;
            return 0;
        }
        return old_target;
    }
}
