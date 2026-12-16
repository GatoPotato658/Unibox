#pragma once

#include "os.hpp"
#include "libc.hpp"

namespace estra::detail
{
    class emitter
    {
    public:
        emitter(u8 *begin, usize capacity) : m_p(begin), m_capacity(capacity), m_ok(begin != nullptr) {}

        u8 *ptr() const { return m_p; }

        usize size() const { return m_size; }

        usize remaining() const { return m_capacity - m_size; }

        bool ok() const { return m_ok; }

        void u8v(u8 v) { write(&v, 1); }

        void u16v(u16 v) { write(&v, 2); }

        void u32v(u32 v) { write(&v, 4); }

        void u64v(u64 v) { write(&v, 8); }

        void bytes(const void *p, usize n) { write(p, n); }

        void write(const void *p, usize n)
        {
            if (!reserve(n))
                return;
            if (n == 0)
                return;
            if (!p)
            {
                m_ok = false;
                return;
            }
            detail::memcpy(m_p, p, n);
            m_p += n;
            m_size += n;
        }

        void rel32(i64 target)
        {
            const i64 d = target - reinterpret_cast<i64>(m_p) - 4;
            u32v(static_cast<u32>(d));
        }

        void jmp_rel32(i64 target)
        {
            if (reserve(5))
            {
                u8v(0xE9);
                rel32(target);
            }
        }

        void call_rel32(i64 target)
        {
            if (reserve(5))
            {
                u8v(0xE8);
                rel32(target);
            }
        }

        void ret() { u8v(0xC3); }

        void nop(usize n)
        {
            if (reserve(n) && n != 0)
            {
                detail::memset(m_p, 0x90, n);
                m_p += n;
                m_size += n;
            }
        }

        void int3() { u8v(0xCC); }

        void jmp_abs(uptr target)
        {
#if defined(_M_X64) || defined(__x86_64__)
            if (!reserve(14))
                return;
            u8v(0xFF);
            u8v(0x25);
            u32v(0);
            u64v(target);
#else
            if (!reserve(6))
                return;
            u8v(0x68);
            u32v(static_cast<u32>(target));
            u8v(0xC3);
#endif
        }

        void push_imm32(u32 v)
        {
            if (reserve(5))
            {
                u8v(0x68);
                u32v(v);
            }
        }

    private:
        bool reserve(usize n)
        {
            if (n > remaining())
                m_ok = false;
            return m_ok;
        }

        u8 *m_p;
        usize m_capacity;
        usize m_size{0};
        bool m_ok;
    };

    inline i64 rel_delta(const void *from_end_of_insn, const void *to)
    {
        return static_cast<i64>(reinterpret_cast<uptr>(to)) -
               static_cast<i64>(reinterpret_cast<uptr>(from_end_of_insn));
    }

    inline bool fits_rel32(i64 d)
    {
        return d >= -2147483648LL && d <= 2147483647LL;
    }

    inline bool in_rel32_range(const void *from_insn_end, const void *to)
    {
        return fits_rel32(rel_delta(from_insn_end, to));
    }
}
