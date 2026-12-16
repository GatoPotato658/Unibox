#include <estra/estra.hpp>
#include "relocate.hpp"
#include "emitter.hpp"
#include "allocator.hpp"
#include "os.hpp"

#include "libc.hpp"

namespace estra
{
#if ESTRA_ARCH_X64
    constexpr usize jmp_size = 14;
    constexpr usize rel_jmp_size = 5;
    constexpr usize trampoline_capacity = 256;
#else
    constexpr usize jmp_size = 5;
    constexpr usize trampoline_capacity = 128;
#endif

    static detail::spin_lock g_list_lock;
    static detail::spin_lock g_patch_lock;
    static inline_hook *g_head;

    template <typename T> static T read_operand(const u8 *address)
    {
        T value;
        detail::memcpy(&value, address, sizeof(value));
        return value;
    }

    static u8 *jump_destination(u8 *code)
    {
        if (code[0] == 0xE9)
            return code + 5 + read_operand<i32>(code + 1);
        if (code[0] == 0xEB)
            return code + 2 + read_operand<i8>(code + 1);
        if (code[0] == 0xFF && code[1] == 0x25)
        {
#if ESTRA_ARCH_X64
            const u8 *slot = code + 6 + read_operand<i32>(code + 2);
#else
            const u8 *slot = read_operand<const u8 *>(code + 2);
#endif
            return read_operand<u8 *>(slot);
        }
#if ESTRA_ARCH_X64
        if (code[0] == 0xFF && code[1] == 0x24 && code[2] == 0x25)
        {
            const uptr slot = read_operand<u32>(code + 3);
            return read_operand<u8 *>(reinterpret_cast<const u8 *>(slot));
        }
        if (code[0] == 0x48 && code[1] == 0xB8 && code[10] == 0xFF && code[11] == 0xE0)
            return read_operand<u8 *>(code + 2);
#else
        if (code[0] == 0xB8 && code[5] == 0xFF && code[6] == 0xE0)
            return read_operand<u8 *>(code + 1);
#endif
        if (code[0] == 0x68 && code[5] == 0xC3)
            return reinterpret_cast<u8 *>(static_cast<uptr>(read_operand<u32>(code + 1)));
        return code;
    }

    static u8 *follow_existing_hook(u8 *target)
    {
        constexpr int max_depth = 16;
        for (int depth = 0; target && depth < max_depth; ++depth)
        {
            u8 *next = jump_destination(target);
            if (next == target)
                break;
            target = next;
        }
        return target;
    }

    void inline_hook::link()
    {
        detail::scoped_lock lk(g_list_lock);
        m_next = g_head;
        m_prev = nullptr;
        if (g_head)
            g_head->m_prev = this;
        g_head = this;
    }

    void inline_hook::unlink()
    {
        detail::scoped_lock lk(g_list_lock);
        unlink_locked();
    }

    void inline_hook::unlink_locked()
    {
        if (m_prev)
            m_prev->m_next = m_next;
        else if (g_head == this)
            g_head = m_next;
        if (m_next)
            m_next->m_prev = m_prev;
        m_next = m_prev = nullptr;
    }

    inline_hook::inline_hook(inline_hook &&o) noexcept
    {
        *this = static_cast<inline_hook &&>(o);
    }

    inline_hook &inline_hook::operator=(inline_hook &&o) noexcept
    {
        if (this != &o)
        {
            reset();
            if (valid())
                return *this;
            detail::scoped_lock lk(g_list_lock);
            m_target = o.m_target;
            m_destination = o.m_destination;
            m_trampoline = o.m_trampoline;
            m_trampoline_size = o.m_trampoline_size;
            m_patch_size = o.m_patch_size;
            m_enabled = o.m_enabled;
            m_abs_jump = o.m_abs_jump;
            m_error = o.m_error;
            m_flags = o.m_flags;
            detail::memcpy(m_original, o.m_original, sizeof(m_original));
            detail::memcpy(m_boundary_map, o.m_boundary_map, sizeof(m_boundary_map));
            detail::memcpy(m_boundary_len, o.m_boundary_len, sizeof(m_boundary_len));
            m_boundary_count = o.m_boundary_count;

            if (o.m_next || o.m_prev || g_head == &o)
            {
                m_next = o.m_next;
                m_prev = o.m_prev;
                if (m_prev)
                    m_prev->m_next = this;
                else if (g_head == &o)
                    g_head = this;
                if (m_next)
                    m_next->m_prev = this;
                o.m_next = o.m_prev = nullptr;
            }
            o.m_target = o.m_destination = nullptr;
            o.m_patch_size = o.m_trampoline_size = 0;
            o.m_boundary_count = 0;
            o.m_trampoline = nullptr;
            o.m_enabled = false;
        }
        return *this;
    }

    inline_hook::~inline_hook()
    {
        reset();
        if (valid())
            unlink();
    }

    inline_hook inline_hook::create(void *target, void *destination, u32 flags, error *err)
    {
        inline_hook h;
        h.m_target = static_cast<u8 *>(target);
        h.m_destination = static_cast<u8 *>(destination);
        h.m_flags = flags;

        if (h.build() && ((flags & flag_start_disabled) || h.enable()))
            h.link();
        else
            h.release();

        if (err)
            *err = h.m_error;
        return h;
    }

    bool inline_hook::build()
    {
        if (!m_target || !m_destination)
        {
            m_error = error::invalid_argument;
            return false;
        }

        if (!(m_flags & flag_no_follow))
        {
            m_target = follow_existing_hook(m_target);
            if (!m_target)
            {
                m_error = error::invalid_argument;
                return false;
            }
        }

#if ESTRA_ARCH_X64
        const i64 rel = detail::rel_delta(m_target + 5, m_destination);
        const bool use_rel = detail::fits_rel32(rel);
        const usize required_bytes = use_rel ? rel_jmp_size : jmp_size;
        m_abs_jump = !use_rel;
#else
        const usize required_bytes = jmp_size;
        m_abs_jump = false;
#endif

        constexpr usize capacity = sizeof(m_original);
        detail::decoded instructions[capacity];
        usize instruction_count = 0;
        usize stolen = 0;
        while (stolen < required_bytes)
        {
            if (instruction_count == capacity ||
                !detail::decode(m_target + stolen, 15, ESTRA_ARCH_X64 != 0, instructions[instruction_count]))
            {
                m_error = error::decode_failed;
                return false;
            }
            stolen += instructions[instruction_count].length;
            ++instruction_count;
        }

        const uptr desired = reinterpret_cast<uptr>(m_target);
        m_trampoline = detail::allocator::global().allocate_near(&desired, 1, trampoline_capacity);
        if (!m_trampoline)
        {
            m_error = error::allocation_failed;
            return false;
        }
        m_trampoline_size = trampoline_capacity;

        u8 source_offsets[capacity];
        uptr relocated_addresses[capacity];
        usize emitted = 0;
        bool ok = detail::build_trampoline(m_trampoline, trampoline_capacity, m_target, stolen, instructions,
                                           instruction_count, source_offsets, relocated_addresses, emitted);

        if (ok && (stolen > sizeof(m_original) || emitted > trampoline_capacity))
            ok = false;

        if (ok)
        {
            detail::emitter out(m_trampoline + emitted, trampoline_capacity - emitted);
            const uptr ret_target = reinterpret_cast<uptr>(m_target) + stolen;
#if ESTRA_ARCH_X64
            const i64 return_delta =
                static_cast<i64>(ret_target) - static_cast<i64>(reinterpret_cast<uptr>(out.ptr()) + 5);
            if (detail::fits_rel32(return_delta))
                out.jmp_rel32(ret_target);
            else
                out.jmp_abs(ret_target);
#else
            out.jmp_rel32(ret_target);
#endif
            ok = out.ok();
            if (ok)
                detail::icache_flush(m_trampoline, emitted + out.size());
        }

        if (!ok)
        {
            detail::allocator::global().free(m_trampoline, m_trampoline_size);
            m_trampoline = nullptr;
            m_error = error::unsupported_instruction;
            return false;
        }

        m_patch_size = stolen;
        m_boundary_count = static_cast<u8>(instruction_count);
        for (usize i = 0; i < instruction_count; ++i)
        {
            m_boundary_map[i] =
                static_cast<u8>(relocated_addresses[i] - reinterpret_cast<uptr>(m_trampoline));
            m_boundary_len[i] = static_cast<u8>(instructions[i].length);
        }
        detail::memcpy(m_original, m_target, stolen);
        m_error = error::ok;
        return true;
    }

    bool inline_hook::write_patch(bool enabling, detail::freeze_guard *freeze)
    {
        u8 *target = m_target;
        const usize stolen = m_patch_size;
        if (enabling && freeze)
        {
            detail::freeze_guard::ip_fixup fix[32];
            usize off = 0;
            for (usize i = 0; i < m_boundary_count; ++i)
            {
                fix[i].from = reinterpret_cast<uptr>(target) + off;
                fix[i].to = reinterpret_cast<uptr>(m_trampoline) + m_boundary_map[i];
                off += m_boundary_len[i];
            }
            if (!freeze->fixup_ip(target, stolen, fix, m_boundary_count))
            {
                m_trampoline_size = 0;
                m_error = error::os_error;
                return false;
            }
        }
        if (enabling)
        {
            detail::emitter e(target, stolen);
#if ESTRA_ARCH_X64
            if (m_abs_jump)
                e.jmp_abs(reinterpret_cast<uptr>(m_destination));
            else
                e.jmp_rel32(reinterpret_cast<uptr>(m_destination));
#else
            e.jmp_rel32(reinterpret_cast<uptr>(m_destination));
#endif
            e.nop(stolen - e.size());
        }
        else
            detail::memcpy(target, m_original, stolen);

        m_enabled = enabling;
        m_error = error::ok;
        return true;
    }

    usize inline_hook::change_group(bool enabling, detail::freeze_guard *freeze, inline_hook *last)
    {
        u32 previous = 0;
        const bool writable = detail::vm_protect(m_target, m_patch_size, detail::va_rwx, &previous);
        usize changed = 0;
        uptr begin = reinterpret_cast<uptr>(m_target);
        uptr end = begin + m_patch_size;
        for (inline_hook *hook = this;; hook = hook->m_next)
        {
            if (!writable)
                hook->m_error = error::protection_failed;
            else if (hook->write_patch(enabling, freeze))
            {
                ++changed;
                const uptr address = reinterpret_cast<uptr>(hook->m_target);
                if (address < begin)
                    begin = address;
                if (address + hook->m_patch_size > end)
                    end = address + hook->m_patch_size;
            }
            if (hook == last)
                break;
        }
        if (!writable)
            return 0;

        if (previous != detail::va_rwx && !detail::vm_protect(m_target, m_patch_size, previous))
        {
            for (inline_hook *hook = this;; hook = hook->m_next)
            {
                if (hook->m_enabled == enabling)
                    hook->m_error = error::protection_failed;
                if (hook == last)
                    break;
            }
        }
        if (changed)
            detail::icache_flush(reinterpret_cast<void *>(begin), end - begin);
        return changed;
    }

    bool inline_hook::set_enabled(bool enabling)
    {
        detail::scoped_lock patch_lk(g_patch_lock);
        if (m_enabled == enabling)
            return true;
        if (!valid())
        {
            m_error = error::invalid_argument;
            return false;
        }
        if (m_flags & flag_no_freeze)
            return change_group(enabling, nullptr, this) != 0;

        detail::freeze_guard freeze;
        if (!freeze.ok())
        {
            m_error = error::os_error;
            return false;
        }
        return change_group(enabling, &freeze, this) != 0;
    }

    bool inline_hook::enable()
    {
        return set_enabled(true);
    }

    bool inline_hook::disable()
    {
        return set_enabled(false);
    }

    void inline_hook::release()
    {
        if (!m_enabled && m_trampoline && m_trampoline_size)
            detail::allocator::global().free(m_trampoline, m_trampoline_size);
        m_target = m_destination = m_trampoline = nullptr;
        m_patch_size = m_trampoline_size = 0;
        m_boundary_count = 0;
        m_enabled = false;
    }

    void inline_hook::reset()
    {
        if (!valid())
            return;
        detail::scoped_lock lk(g_list_lock);
        if (!disable())
            return;
        unlink_locked();
        release();
    }

    const u8 *inline_hook::original_bytes(usize *count) const
    {
        if (count)
            *count = m_patch_size;
        return m_original;
    }

    inline_hook *inline_hook::registered_head()
    {
        return g_head;
    }

    usize inline_hook::batch_all(bool enabling)
    {
        detail::scoped_lock lk(g_list_lock);
        detail::scoped_lock patch_lk(g_patch_lock);
        return batch_locked(enabling);
    }

    usize inline_hook::batch_locked(bool enabling)
    {
        inline_hook *first = g_head;
        while (first && first->m_enabled == enabling)
            first = first->m_next;
        if (!first)
            return 0;

        bool needs_freeze = false;
        for (inline_hook *h = first; h; h = h->m_next)
            if (h->m_enabled != enabling && !(h->m_flags & flag_no_freeze))
            {
                needs_freeze = true;
                break;
            }

        const auto run = [&](detail::freeze_guard *freeze)
        {
            const usize page_size = detail::os_page_size();
            usize total = 0;
            for (inline_hook *h = first; h; h = h->m_next)
            {
                if (h->m_enabled == enabling)
                    continue;
                const bool no_freeze = (h->m_flags & flag_no_freeze) != 0;
                if (!no_freeze && !freeze)
                {
                    h->m_error = error::os_error;
                    continue;
                }
                const uptr page = reinterpret_cast<uptr>(h->m_target) & ~(page_size - 1);
                const auto on_page = [page, page_size](const inline_hook *hook)
                {
                    const uptr address = reinterpret_cast<uptr>(hook->m_target);
                    return address >= page && address - page <= page_size - hook->m_patch_size;
                };
                inline_hook *last = h;
                if (on_page(h))
                {
                    while (inline_hook *next = last->m_next)
                    {
                        if (next->m_enabled == enabling || ((next->m_flags ^ h->m_flags) & flag_no_freeze) ||
                            !on_page(next))
                            break;
                        last = next;
                    }
                }
                total += h->change_group(enabling, no_freeze ? nullptr : freeze, last);
                h = last;
            }
            return total;
        };
        if (needs_freeze)
        {
            detail::freeze_guard freeze;
            if (freeze.ok())
                return run(&freeze);
        }
        return run(nullptr);
    }

    usize inline_hook::disable_all()
    {
        return batch_all(false);
    }

    usize inline_hook::enable_all()
    {
        return batch_all(true);
    }

    void inline_hook::reset_all()
    {
        detail::scoped_lock lk(g_list_lock);
        detail::scoped_lock patch_lk(g_patch_lock);
        batch_locked(false);
        for (inline_hook *h = g_head; h;)
        {
            inline_hook *next = h->m_next;
            if (!h->m_enabled)
            {
                h->unlink_locked();
                h->release();
            }
            h = next;
        }
    }
}
