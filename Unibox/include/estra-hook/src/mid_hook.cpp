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
        u8 *target;
        u8 *stub;
        usize stub_size;
        u8 saved[32];
        usize patch_size;
        u32 flags;
        bool enabled;
    };

    enum class xmm_operation : u8
    {
        load = 0x6F,
        store = 0x7F
    };

#if ESTRA_ARCH_X64
    static void emit_movdqu(detail::emitter &e, int xmm, xmm_operation operation)
    {
        e.u8v(0xF3);
        if (xmm >= 8)
            e.u8v(0x44);
        e.u8v(0x0F);
        e.u8v(static_cast<u8>(operation));
        const u32 offset = static_cast<u32>(8 + xmm * 16);
        e.u8v(static_cast<u8>((offset <= 127 ? 0x44 : 0x84) | ((xmm & 7) << 3)));
        e.u8v(0x24);
        if (offset <= 127)
            e.u8v(static_cast<u8>(offset));
        else
            e.u32v(offset);
    }

    static void emit_ctx_save(detail::emitter &e, uptr target_next, uptr handler)
    {
        e.u8v(0x9C);
        static const u8 pushes[] = {0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57};
        for (u8 b : pushes)
            e.u8v(b);
        for (u8 r = 8; r < 16; ++r)
        {
            e.u8v(0x41);
            e.u8v(static_cast<u8>(0x50 + (r - 8)));
        }
        e.u8v(0x48);
        e.u8v(0x81);
        e.u8v(0xEC);
        e.u32v(0x108);
        for (int k = 0; k < 16; ++k)
            emit_movdqu(e, k, xmm_operation::store);
        e.u8v(0x48);
        e.u8v(0xB8);
        e.u64v(target_next);
        e.u8v(0x48);
        e.u8v(0x89);
        e.u8v(0x04);
        e.u8v(0x24);
#if ESTRA_OS_WINDOWS
        e.u8v(0x48);
        e.u8v(0x8D);
        e.u8v(0x0C);
        e.u8v(0x24);
#else
        e.u8v(0x48);
        e.u8v(0x8D);
        e.u8v(0x3C);
        e.u8v(0x24);
#endif
        e.u8v(0x48);
        e.u8v(0x8B);
        e.u8v(0xDC);
        e.u8v(0x48);
        e.u8v(0x83);
        e.u8v(0xE4);
        e.u8v(0xF0);
        e.u8v(0x48);
        e.u8v(0x83);
        e.u8v(0xEC);
        e.u8v(0x20);
        e.u8v(0x48);
        e.u8v(0xB8);
        e.u64v(handler);
        e.u8v(0xFF);
        e.u8v(0xD0);
        e.u8v(0x48);
        e.u8v(0x8B);
        e.u8v(0xE3);
    }

    static void emit_ctx_restore(detail::emitter &e)
    {
        for (int k = 0; k < 16; ++k)
            emit_movdqu(e, k, xmm_operation::load);
        e.u8v(0x48);
        e.u8v(0x81);
        e.u8v(0xC4);
        e.u32v(0x108);
        for (u8 r = 15; r >= 8; --r)
        {
            e.u8v(0x41);
            e.u8v(static_cast<u8>(0x58 + (r - 8)));
        }
        static const u8 pops[] = {0x5F, 0x5E, 0x5D, 0x5B, 0x5A, 0x59, 0x58};
        for (u8 b : pops)
            e.u8v(b);
        e.u8v(0x9D);
    }
#else
    static void emit_movdqu(detail::emitter &e, int xmm, xmm_operation operation)
    {
        e.u8v(0xF3);
        e.u8v(0x0F);
        e.u8v(static_cast<u8>(operation));
        e.u8v(static_cast<u8>(0x44 | (xmm << 3)));
        e.u8v(0x24);
        e.u8v(static_cast<u8>(4 + xmm * 16));
    }

    static void emit_ctx_save(detail::emitter &e, uptr target_next, uptr handler)
    {
        e.u8v(0x9C);
        e.u8v(0x60);
        e.u8v(0x81);
        e.u8v(0xEC);
        e.u32v(0x84);
        e.u8v(0xC7);
        e.u8v(0x04);
        e.u8v(0x24);
        e.u32v(static_cast<u32>(target_next));
        for (int k = 0; k < 8; ++k)
            emit_movdqu(e, k, xmm_operation::store);
        e.u8v(0x8D);
        e.u8v(0x04);
        e.u8v(0x24);
        e.u8v(0x50);
        e.u8v(0xB8);
        e.u32v(static_cast<u32>(handler));
        e.u8v(0xFF);
        e.u8v(0xD0);
        e.u8v(0x83);
        e.u8v(0xC4);
        e.u8v(0x04);
    }

    static void emit_ctx_restore(detail::emitter &e)
    {
        for (int k = 0; k < 8; ++k)
            emit_movdqu(e, k, xmm_operation::load);
        e.u8v(0x81);
        e.u8v(0xC4);
        e.u32v(0x84);
        e.u8v(0x61);
        e.u8v(0x9D);
    }
#endif

    static constexpr usize mid_stub_cap = 512;

    mid_hook mid_hook::create(void *target, mid_hook_fn handler, u32 flags, error *err)
    {
        mid_hook h;
        const auto fail = [&](error e)
        {
            if (err)
                *err = e;
            h.m_error = e;
            return static_cast<mid_hook &&>(h);
        };

        if (!target || !handler)
            return fail(error::invalid_argument);

        u8 *t = static_cast<u8 *>(target);
        const uptr address = reinterpret_cast<uptr>(t);
        detail::vm_region region;
        if (!detail::vm_query(t, region) || !region.allocated || !(region.access & detail::va_r) ||
            address < region.base || address - region.base >= region.size)
            return fail(error::invalid_argument);
        const usize available = region.size - (address - region.base);
        usize stolen = 0;
        detail::decoded ix;
        detail::decoded boundary[32];
        usize nb = 0;

        while (stolen < 5)
        {
            if (stolen >= available)
                return fail(error::decode_failed);
            const usize remaining = available - stolen;
            const usize limit = remaining < 15 ? remaining : 15;
            if (!detail::decode(t + stolen, limit, ESTRA_ARCH_X64 != 0, ix) || !ix.ok() || ix.length > limit)
                return fail(error::decode_failed);
            if (nb >= 32)
                return fail(error::decode_failed);
            boundary[nb++] = ix;
            stolen += ix.length;
        }
        if (stolen > sizeof(((mid_hook_impl *)nullptr)->saved))
            return fail(error::not_enough_space);

        uptr desired[1] = {reinterpret_cast<uptr>(t)};
        u8 *stub = detail::allocator::global().allocate_near(desired, 1, mid_stub_cap);
        if (!stub)
            return fail(error::allocation_failed);

        detail::emitter e(stub, mid_stub_cap);
        emit_ctx_save(e, reinterpret_cast<uptr>(t) + stolen, reinterpret_cast<uptr>(handler));
        emit_ctx_restore(e);
        if (!e.ok() || e.remaining() < 5)
        {
            detail::allocator::global().free(stub, mid_stub_cap);
            return fail(error::not_enough_space);
        }

        usize emitted = 0;
        if (!detail::build_trampoline(e.ptr(), e.remaining() - 5, t, stolen, boundary, nb, nullptr, nullptr,
                                      emitted) ||
            emitted > e.remaining() - 5)
        {
            detail::allocator::global().free(stub, mid_stub_cap);
            return fail(error::unsupported_instruction);
        }
        e = detail::emitter(e.ptr() + emitted, mid_stub_cap - e.size() - emitted);
#if ESTRA_ARCH_X64
        if (!detail::in_rel32_range(t + 5, stub) || !detail::in_rel32_range(e.ptr() + 5, t + stolen))
        {
            detail::allocator::global().free(stub, mid_stub_cap);
            return fail(error::allocation_failed);
        }
#endif
        e.jmp_rel32(reinterpret_cast<uptr>(t) + stolen);
        if (!e.ok())
        {
            detail::allocator::global().free(stub, mid_stub_cap);
            return fail(error::not_enough_space);
        }
        detail::icache_flush(stub, static_cast<usize>(e.ptr() - stub));

        mid_hook_impl *impl =
            reinterpret_cast<mid_hook_impl *>(detail::allocator::global().allocate(sizeof(mid_hook_impl)));
        if (!impl)
        {
            detail::allocator::global().free(stub, mid_stub_cap);
            return fail(error::allocation_failed);
        }

        impl->target = t;
        impl->stub = stub;
        impl->stub_size = mid_stub_cap;
        impl->patch_size = stolen;
        impl->flags = flags;
        impl->enabled = false;
        detail::memcpy(impl->saved, t, stolen);
        h.m_impl = impl;
        h.m_error = error::ok;

        if (!(flags & flag_start_disabled) && !h.enable())
        {
            const error failure = h.m_error;
            h.reset();
            h.m_error = failure;
            if (err)
                *err = failure;
            return h;
        }
        if (err)
            *err = error::ok;
        return h;
    }

    static bool write_mid_patch(mid_hook_impl &hook, bool enabling, error &result)
    {
        u32 previous = 0;
        if (!detail::vm_protect(hook.target, hook.patch_size, detail::va_rwx, &previous))
        {
            result = error::protection_failed;
            return false;
        }

        bool written = true;
        if (enabling)
        {
            detail::emitter jump(hook.target, hook.patch_size);
            jump.jmp_rel32(reinterpret_cast<uptr>(hook.stub));
            jump.nop(hook.patch_size - jump.size());
            written = jump.ok();
        }
        if (!enabling || !written)
            detail::memcpy(hook.target, hook.saved, hook.patch_size);

        const bool restored = detail::vm_protect(hook.target, hook.patch_size, previous, nullptr);
        detail::icache_flush(hook.target, hook.patch_size);
        hook.enabled = enabling && written;
        result = written && restored ? error::ok : error::protection_failed;
        return written;
    }

    bool mid_hook::set_enabled(bool enabling)
    {
        auto *hook = static_cast<mid_hook_impl *>(m_impl);
        if (!hook)
            return false;
        if (hook->enabled == enabling)
            return true;
        if (hook->flags & flag_no_freeze)
            return write_mid_patch(*hook, enabling, m_error);

        detail::freeze_guard freeze;
        if (!freeze.ok())
        {
            m_error = error::os_error;
            return false;
        }
        return write_mid_patch(*hook, enabling, m_error);
    }

    bool mid_hook::enable()
    {
        return set_enabled(true);
    }

    bool mid_hook::disable()
    {
        return set_enabled(false);
    }

    void mid_hook::reset()
    {
        if (!m_impl || !disable())
            return;
        auto *hook = static_cast<mid_hook_impl *>(m_impl);
        detail::allocator::global().free(hook->stub, hook->stub_size);
        detail::allocator::global().free(reinterpret_cast<u8 *>(hook), sizeof(mid_hook_impl));
        m_impl = nullptr;
    }

    bool mid_hook::enabled() const
    {
        const mid_hook_impl *hook = static_cast<const mid_hook_impl *>(m_impl);
        return hook && hook->enabled;
    }

    mid_hook::mid_hook(mid_hook &&o) noexcept : m_impl(o.m_impl), m_error(o.m_error)
    {
        o.m_impl = nullptr;
    }

    mid_hook &mid_hook::operator=(mid_hook &&o) noexcept
    {
        if (this != &o)
        {
            reset();
            if (valid())
                return *this;
            m_impl = o.m_impl;
            m_error = o.m_error;
            o.m_impl = nullptr;
        }
        return *this;
    }

    mid_hook::~mid_hook()
    {
        reset();
        if (m_impl)
            detail::allocator::global().free(static_cast<u8 *>(m_impl), sizeof(mid_hook_impl));
    }
}
