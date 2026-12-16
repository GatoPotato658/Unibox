#include <estra/estra.hpp>
#include "decoder.hpp"
#include "emitter.hpp"
#include "allocator.hpp"
#include "os.hpp"

#include "libc.hpp"

#if ESTRA_OS_WINDOWS
#include <windows.h>
#else
#include "sys_linux.hpp"
#endif

namespace estra
{
    template <typename Hook> static auto on_failure(Hook &hook, error &status, error *output)
    {
        return [&hook, &status, output](error reason)
        {
            status = reason;
            if (output)
                *output = reason;
            return static_cast<Hook &&>(hook);
        };
    }

    call_hook call_hook::create(void *call_site, void *destination, u32 flags, error *err)
    {
        call_hook h;
        const auto fail = on_failure(h, h.m_error, err);

        if (!call_site || !destination)
            return fail(error::invalid_argument);

        u8 *site = static_cast<u8 *>(call_site);
        detail::decoded ix;
        if (!detail::decode(site, 15, ESTRA_ARCH_X64 != 0, ix) || ix.opcode != 0xE8 || !ix.rel_imm())
            return fail(error::unsupported_instruction);

        h.m_site = site;
        h.m_destination = destination;
        h.m_original_callee = reinterpret_cast<void *>(reinterpret_cast<uptr>(site) + ix.branch_target());
        h.m_saved_len = ix.length;
        detail::memcpy(h.m_saved, site, ix.length);

        const i64 d = detail::rel_delta(site + 5, destination);
        if (!detail::fits_rel32(d))
        {
            uptr desired[1] = {reinterpret_cast<uptr>(site)};
            u8 *stub = detail::allocator::global().allocate_near(desired, 1, 32);
            if (!stub)
            {
                h.m_site = nullptr;
                return fail(error::allocation_failed);
            }
            detail::emitter e(stub, 32);
            e.jmp_abs(reinterpret_cast<uptr>(destination));
            if (!e.ok())
            {
                detail::allocator::global().free(stub, 32);
                h.m_site = nullptr;
                return fail(error::not_enough_space);
            }
            detail::icache_flush(stub, e.size());
            h.m_stub = stub;
        }

        if (err)
            *err = error::ok;
        if (flags & flag_start_disabled)
            return h;
        if (!h.enable())
        {
            if (err)
                *err = h.m_error;
            return h;
        }
        return h;
    }

    bool call_hook::enable()
    {
        if (!m_site || !m_destination)
            return false;
        if (m_enabled)
            return true;

        detail::freeze_guard freeze;
        if (!freeze.ok() || !freeze.fixup_ip(m_site, m_saved_len, nullptr, 0))
        {
            m_error = error::os_error;
            return false;
        }
        u32 old_acc = 0;
        if (!detail::vm_protect(m_site, m_saved_len, detail::va_rwx, &old_acc))
        {
            m_error = error::protection_failed;
            return false;
        }
        void *callee = m_stub ? static_cast<void *>(m_stub) : m_destination;
        detail::emitter e(m_site, m_saved_len);
        e.call_rel32(reinterpret_cast<uptr>(callee));
        e.nop(m_saved_len - e.size());
        if (!e.ok())
        {
            if (e.size())
                detail::memcpy(m_site, m_saved, m_saved_len);
            const bool restored = detail::vm_protect(m_site, m_saved_len, old_acc, nullptr);
            if (e.size())
                detail::icache_flush(m_site, m_saved_len);
            m_error = restored ? error::not_enough_space : error::protection_failed;
            return false;
        }
        const bool restored = detail::vm_protect(m_site, m_saved_len, old_acc, nullptr);
        m_error = restored ? error::ok : error::protection_failed;
        detail::icache_flush(m_site, m_saved_len);
        m_enabled = true;
        return true;
    }

    bool call_hook::disable()
    {
        if (!m_site)
            return false;
        if (!m_enabled)
            return true;

        detail::freeze_guard freeze;
        if (!freeze.ok() || !freeze.fixup_ip(m_site, m_saved_len, nullptr, 0))
        {
            m_error = error::os_error;
            return false;
        }
        u32 old_acc = 0;
        if (!detail::vm_protect(m_site, m_saved_len, detail::va_rwx, &old_acc))
        {
            m_error = error::protection_failed;
            return false;
        }
        detail::memcpy(m_site, m_saved, m_saved_len);
        const bool restored = detail::vm_protect(m_site, m_saved_len, old_acc, nullptr);
        m_error = restored ? error::ok : error::protection_failed;
        detail::icache_flush(m_site, m_saved_len);
        m_enabled = false;
        return true;
    }

    void call_hook::reset()
    {
        if (m_enabled && !disable())
            return;
        if (m_stub)
            detail::allocator::global().free(m_stub, 32);
        m_stub = m_site = nullptr;
        m_original_callee = m_destination = nullptr;
    }

    call_hook::call_hook(call_hook &&o) noexcept
    {
        *this = static_cast<call_hook &&>(o);
    }

    call_hook &call_hook::operator=(call_hook &&o) noexcept
    {
        if (this != &o)
        {
            reset();
            if (valid())
                return *this;
            m_site = o.m_site;
            m_destination = o.m_destination;
            m_original_callee = o.m_original_callee;
            m_stub = o.m_stub;
            m_saved_len = o.m_saved_len;
            m_enabled = o.m_enabled;
            m_error = o.m_error;
            detail::memcpy(m_saved, o.m_saved, sizeof(m_saved));
            o.m_site = nullptr;
            o.m_stub = nullptr;
            o.m_enabled = false;
        }
        return *this;
    }

    call_hook::~call_hook()
    {
        reset();
    }

    static bool write_slot(void **slot, void *value, bool enabling, bool &enabled, error &result)
    {
        if (!slot)
            return false;
        if (enabled == enabling)
            return true;

        u32 previous = 0;
        if (!detail::vm_protect(slot, sizeof(*slot), detail::va_rwx, &previous))
        {
            result = error::protection_failed;
            return false;
        }

        *slot = value;
        enabled = enabling;
        result =
            detail::vm_protect(slot, sizeof(*slot), previous, nullptr) ? error::ok : error::protection_failed;
        return true;
    }

    bool iat_hook::enable()
    {
        return write_slot(m_slot, m_destination, true, m_enabled, m_error);
    }

    bool iat_hook::disable()
    {
        return write_slot(m_slot, m_original, false, m_enabled, m_error);
    }

    void iat_hook::reset()
    {
        if (m_enabled && !disable())
            return;
        m_slot = nullptr;
        m_original = m_destination = nullptr;
    }

    iat_hook::iat_hook(iat_hook &&o) noexcept
    {
        *this = static_cast<iat_hook &&>(o);
    }

    iat_hook &iat_hook::operator=(iat_hook &&o) noexcept
    {
        if (this != &o)
        {
            reset();
            if (valid())
                return *this;
            m_slot = o.m_slot;
            m_original = o.m_original;
            m_destination = o.m_destination;
            m_enabled = o.m_enabled;
            m_error = o.m_error;
            o.m_slot = nullptr;
            o.m_enabled = false;
        }
        return *this;
    }

    iat_hook::~iat_hook()
    {
        reset();
    }

#if ESTRA_OS_WINDOWS
    iat_hook iat_hook::create(void *module, const char *dll_name, const char *function_name,
                              void *destination, error *err)
    {
        iat_hook h;
        const auto fail = on_failure(h, h.m_error, err);

        if (!dll_name || !function_name || !destination)
            return fail(error::invalid_argument);

        u8 *base = static_cast<u8 *>(module);
        if (!base)
        {
            base = reinterpret_cast<u8 *>(process::module_base(nullptr));
            if (!base)
                return fail(error::invalid_argument);
        }

        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return fail(error::invalid_argument);
        const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return fail(error::invalid_argument);

        const auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!dir.VirtualAddress)
            return fail(error::not_found);

        const auto *desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress);
        for (; desc->Name; ++desc)
        {
            const char *mod_name = reinterpret_cast<const char *>(base + desc->Name);
            bool match = true;
            for (usize i = 0; dll_name[i] || mod_name[i]; ++i)
            {
                char a = dll_name[i], b = mod_name[i];
                if (a >= 'a' && a <= 'z')
                    a -= 32;
                if (b >= 'a' && b <= 'z')
                    b -= 32;
                if (a != b)
                {
                    match = false;
                    break;
                }
            }
            if (!match)
                continue;

            const auto *thunk = reinterpret_cast<const IMAGE_THUNK_DATA *>(
                base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
            auto *iat = reinterpret_cast<IMAGE_THUNK_DATA *>(base + desc->FirstThunk);

            for (; thunk->u1.AddressOfData; ++thunk, ++iat)
            {
                if (IMAGE_SNAP_BY_ORDINAL(thunk->u1.Ordinal))
                    continue;
                const auto *imp =
                    reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + thunk->u1.AddressOfData);
                if (detail::strcmp(imp->Name, function_name) == 0)
                {
                    h.m_slot = reinterpret_cast<void **>(&iat->u1.Function);
                    h.m_original = reinterpret_cast<void *>(iat->u1.Function);
                    h.m_destination = destination;
                    h.enable();
                    if (err)
                        *err = h.m_error;
                    return h;
                }
            }
        }
        return fail(error::not_found);
    }

    iat_hook iat_hook::create(void *module, const char *dll_name, u16 ordinal, void *destination, error *err)
    {
        iat_hook h;
        const auto fail = on_failure(h, h.m_error, err);
        if (!dll_name || !destination)
            return fail(error::invalid_argument);

        u8 *base = static_cast<u8 *>(module);
        if (!base)
        {
            base = reinterpret_cast<u8 *>(process::module_base(nullptr));
            if (!base)
                return fail(error::invalid_argument);
        }

        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return fail(error::invalid_argument);
        const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);

        const auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!dir.VirtualAddress)
            return fail(error::not_found);

        const auto *desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress);
        for (; desc->Name; ++desc)
        {
            const auto *thunk = reinterpret_cast<const IMAGE_THUNK_DATA *>(
                base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
            auto *iat = reinterpret_cast<IMAGE_THUNK_DATA *>(base + desc->FirstThunk);
            for (; thunk->u1.AddressOfData; ++thunk, ++iat)
            {
                if (IMAGE_SNAP_BY_ORDINAL(thunk->u1.Ordinal) && IMAGE_ORDINAL(thunk->u1.Ordinal) == ordinal)
                {
                    h.m_slot = reinterpret_cast<void **>(&iat->u1.Function);
                    h.m_original = reinterpret_cast<void *>(iat->u1.Function);
                    h.m_destination = destination;
                    h.enable();
                    if (err)
                        *err = h.m_error;
                    return h;
                }
            }
        }
        return fail(error::not_found);
    }
#elif ESTRA_OS_LINUX
    iat_hook iat_hook::create(void *module, const char *function_name, void *destination, error *err)
    {
        iat_hook h;
        const auto fail = on_failure(h, h.m_error, err);
        if (!function_name || !destination)
            return fail(error::invalid_argument);

        const uptr want_base =
            module ? reinterpret_cast<uptr>(module) : reinterpret_cast<uptr>(detail::module_find(nullptr));
        if (!want_base)
            return fail(error::not_found);

        const u8 *mbase = reinterpret_cast<const u8 *>(want_base);
        const auto *eh = reinterpret_cast<const detail::elf_ehdr *>(mbase);
        if (eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F')
            return fail(error::not_found);

        const detail::elf_dyn *dyn = nullptr;
        const auto *ph = reinterpret_cast<const detail::elf_phdr *>(mbase + eh->e_phoff);
        for (int i = 0; i < eh->e_phnum; ++i)
            if (ph[i].p_type == detail::pt_dynamic)
                dyn = reinterpret_cast<const detail::elf_dyn *>(mbase + ph[i].p_vaddr);
        if (!dyn)
            return fail(error::not_found);

        const detail::elf_sym *symtab = nullptr;
        const char *strtab = nullptr;
        const detail::elf_rela *jmprel = nullptr;
        usize pltrelsz = 0;
        bool rela = true;
        void **slot = nullptr;
        void *orig = nullptr;

        for (const detail::elf_dyn *d = dyn; d->d_tag != detail::dt_null; ++d)
        {
            switch (d->d_tag)
            {
            case detail::dt_symtab:
                symtab = reinterpret_cast<const detail::elf_sym *>(mbase + d->d_un.d_ptr);
                break;
            case detail::dt_strtab:
                strtab = reinterpret_cast<const char *>(mbase + d->d_un.d_ptr);
                break;
            case detail::dt_jmprel:
                jmprel = reinterpret_cast<const detail::elf_rela *>(mbase + d->d_un.d_ptr);
                break;
            case detail::dt_pltrelsz:
                pltrelsz = d->d_un.d_val;
                break;
            case detail::dt_pltrel:
                rela = d->d_un.d_val == detail::dt_rela_tag;
                break;
            default:
                break;
            }
        }
        if (!symtab || !strtab || !jmprel || !pltrelsz)
            return fail(error::not_found);

        const usize n = pltrelsz / (rela ? sizeof(detail::elf_rela) : sizeof(detail::elf_rel));
        for (usize i = 0; i < n && !slot; ++i)
        {
            uptr r_off;
            u64 r_info;
            if (rela)
            {
                const detail::elf_rela *r = jmprel + i;
                r_off = r->r_offset;
                r_info = r->r_info;
            }
            else
            {
                const detail::elf_rel *r = reinterpret_cast<const detail::elf_rel *>(jmprel) + i;
                r_off = r->r_offset;
                r_info = r->r_info;
            }
#if ESTRA_ARCH_X64
            const usize si = detail::elf_r_sym(r_info);
#else
            const usize si = detail::elf_r_sym(r_info);
#endif
            const char *name = strtab + symtab[si].st_name;
            if (detail::strcmp(name, function_name) == 0)
            {
                slot = reinterpret_cast<void **>(const_cast<u8 *>(mbase + r_off));
                orig = *slot;
            }
        }

        if (!slot)
            return fail(error::not_found);
        h.m_slot = slot;
        h.m_original = orig;
        h.m_destination = destination;
        h.enable();
        if (err)
            *err = h.m_error;
        return h;
    }
#endif

    vmt_hook vmt_hook::create(void *object, usize count, error *err)
    {
        vmt_hook h;
        const auto fail = on_failure(h, h.m_error, err);
        if (!object)
            return fail(error::invalid_argument);

        void **vt = *reinterpret_cast<void ***>(object);
        if (!vt)
            return fail(error::invalid_argument);

        if (!count)
        {
            while (count < 512)
            {
                detail::vm_region r;
                if (!detail::vm_query(vt[count], r) || !r.allocated || !(r.access & detail::va_x))
                    break;
                ++count;
            }
        }
        if (!count)
            return fail(error::not_found);
        if (count > static_cast<usize>(-1) / sizeof(void *))
            return fail(error::invalid_argument);

        void **shadow =
            reinterpret_cast<void **>(detail::allocator::global().allocate(count * sizeof(void *)));
        if (!shadow)
            return fail(error::allocation_failed);

        detail::memcpy(shadow, vt, count * sizeof(void *));
        h.m_shadow = shadow;
        h.m_live = vt;
        h.m_count = count;
        if (err)
            *err = error::ok;
        return h;
    }

    bool vmt_hook::swap(usize index, void *destination)
    {
        if (!m_shadow || index >= m_count)
            return false;
        m_shadow[index] = destination;
        return true;
    }

    void *vmt_hook::entry(usize index) const
    {
        if (index >= m_count)
            return nullptr;
        return m_shadow[index];
    }

    bool vmt_hook::apply(void *object)
    {
        if (!m_shadow || !object)
            return false;
        auto **slot = reinterpret_cast<void ***>(object);
        for (usize i = 0; i < m_applied_n; ++i)
            if (m_applied[i] == object)
                return *slot == m_shadow;
        if (*slot != m_live)
            return false;
        if (m_applied_n >= m_applied_cap)
        {
            if (m_applied_cap > static_cast<usize>(-1) / sizeof(void *) / 2)
                return false;
            const usize ncap = m_applied_cap ? m_applied_cap * 2 : 8;
            void **na =
                reinterpret_cast<void **>(detail::allocator::global().allocate(ncap * sizeof(void *)));
            if (!na)
                return false;
            if (m_applied)
                detail::memcpy(na, m_applied, m_applied_n * sizeof(void *));
            if (m_applied)
                detail::allocator::global().free(reinterpret_cast<u8 *>(m_applied),
                                                 m_applied_cap * sizeof(void *));
            m_applied = na;
            m_applied_cap = ncap;
        }
        m_applied[m_applied_n++] = object;
        *slot = m_shadow;
        return true;
    }

    void vmt_hook::remove(void *object)
    {
        if (!m_shadow || !object)
            return;
        for (usize i = 0; i < m_applied_n; ++i)
        {
            if (m_applied[i] == object)
            {
                auto **slot = reinterpret_cast<void ***>(object);
                if (*slot == m_shadow)
                    *slot = m_live;
                m_applied[i] = m_applied[--m_applied_n];
                break;
            }
        }
    }

    void vmt_hook::reset()
    {
        while (m_applied_n)
        {
            auto **slot = reinterpret_cast<void ***>(m_applied[--m_applied_n]);
            if (*slot == m_shadow)
                *slot = m_live;
        }
        if (m_applied)
            detail::allocator::global().free(reinterpret_cast<u8 *>(m_applied),
                                             m_applied_cap * sizeof(void *));
        if (m_shadow)
            detail::allocator::global().free(reinterpret_cast<u8 *>(m_shadow), m_count * sizeof(void *));
        m_applied = nullptr;
        m_shadow = nullptr;
        m_live = nullptr;
        m_count = m_applied_n = m_applied_cap = 0;
    }

    vmt_hook::vmt_hook(vmt_hook &&o) noexcept
    {
        *this = static_cast<vmt_hook &&>(o);
    }

    vmt_hook &vmt_hook::operator=(vmt_hook &&o) noexcept
    {
        if (this != &o)
        {
            reset();
            m_shadow = o.m_shadow;
            m_live = o.m_live;
            m_count = o.m_count;
            m_applied = o.m_applied;
            m_applied_n = o.m_applied_n;
            m_applied_cap = o.m_applied_cap;
            m_error = o.m_error;
            o.m_shadow = nullptr;
            o.m_applied = nullptr;
            o.m_live = nullptr;
            o.m_count = o.m_applied_n = o.m_applied_cap = 0;
        }
        return *this;
    }

    vmt_hook::~vmt_hook()
    {
        reset();
    }

    vmt_entry_hook vmt_entry_hook::create(void *object, usize index, void *destination, error *err)
    {
        vmt_entry_hook h;
        const auto fail = on_failure(h, h.m_error, err);
        if (!object || !destination)
            return fail(error::invalid_argument);

        void **vt = *reinterpret_cast<void ***>(object);
        if (!vt)
            return fail(error::invalid_argument);

        h.m_slot = &vt[index];
        h.m_original = vt[index];
        h.m_destination = destination;
        h.enable();
        if (err)
            *err = h.m_error;
        return h;
    }

    bool vmt_entry_hook::enable()
    {
        return write_slot(m_slot, m_destination, true, m_enabled, m_error);
    }

    bool vmt_entry_hook::disable()
    {
        return write_slot(m_slot, m_original, false, m_enabled, m_error);
    }

    void vmt_entry_hook::reset()
    {
        if (m_enabled && !disable())
            return;
        m_slot = nullptr;
        m_original = m_destination = nullptr;
    }

    vmt_entry_hook::vmt_entry_hook(vmt_entry_hook &&o) noexcept
    {
        *this = static_cast<vmt_entry_hook &&>(o);
    }

    vmt_entry_hook &vmt_entry_hook::operator=(vmt_entry_hook &&o) noexcept
    {
        if (this != &o)
        {
            reset();
            if (valid())
                return *this;
            m_slot = o.m_slot;
            m_original = o.m_original;
            m_destination = o.m_destination;
            m_enabled = o.m_enabled;
            m_error = o.m_error;
            o.m_slot = nullptr;
            o.m_enabled = false;
        }
        return *this;
    }

    vmt_entry_hook::~vmt_entry_hook()
    {
        reset();
    }

    byte_patch byte_patch::create(void *target, const void *bytes, usize size, error *err)
    {
        byte_patch p;
        const auto fail = on_failure(p, p.m_error, err);
        if (!target || !bytes || !size || size > 64)
            return fail(error::invalid_argument);

        p.m_saved = detail::allocator::global().allocate(2 * size);
        if (!p.m_saved)
            return fail(error::allocation_failed);
        p.m_size = size;
        p.m_patch = p.m_saved + size;
        detail::memcpy(p.m_saved, target, size);
        detail::memcpy(p.m_patch, bytes, size);
        p.m_target = static_cast<u8 *>(target);
        if (err)
            *err = error::ok;
        return p;
    }

    byte_patch byte_patch::create_nop(void *target, usize size, error *err)
    {
        u8 nops[64];
        detail::memset(nops, 0x90, size > 64 ? 64 : size);
        return create(target, nops, size, err);
    }

    bool byte_patch::set_enabled(bool enabling)
    {
        if (!m_target)
            return false;
        if (m_enabled == enabling)
            return true;

        u32 previous = 0;
        if (!detail::vm_protect(m_target, m_size, detail::va_rwx, &previous))
        {
            m_error = error::protection_failed;
            return false;
        }

        detail::memcpy(m_target, enabling ? m_patch : m_saved, m_size);
        const bool restored = detail::vm_protect(m_target, m_size, previous, nullptr);
        detail::icache_flush(m_target, m_size);
        m_enabled = enabling;
        m_error = restored ? error::ok : error::protection_failed;
        return true;
    }

    bool byte_patch::enable()
    {
        return set_enabled(true);
    }

    bool byte_patch::disable()
    {
        return set_enabled(false);
    }

    void byte_patch::reset()
    {
        if (m_enabled && !disable())
            return;
        if (m_saved)
            detail::allocator::global().free(m_saved, 2 * m_size);
        m_saved = m_patch = m_target = nullptr;
        m_size = 0;
    }

    byte_patch::byte_patch(byte_patch &&o) noexcept
    {
        *this = static_cast<byte_patch &&>(o);
    }

    byte_patch &byte_patch::operator=(byte_patch &&o) noexcept
    {
        if (this != &o)
        {
            reset();
            if (valid())
                return *this;
            m_target = o.m_target;
            m_saved = o.m_saved;
            m_patch = o.m_patch;
            m_size = o.m_size;
            m_enabled = o.m_enabled;
            m_error = o.m_error;
            o.m_target = nullptr;
            o.m_saved = nullptr;
            o.m_patch = nullptr;
            o.m_enabled = false;
        }
        return *this;
    }

    byte_patch::~byte_patch()
    {
        if (m_enabled)
            disable();
        if (m_saved)
            detail::allocator::global().free(m_saved, 2 * m_size);
    }

    const char *error_text(error e)
    {
        switch (e)
        {
        case error::ok:
            return "ok";
        case error::invalid_argument:
            return "invalid argument";
        case error::decode_failed:
            return "decode failed";
        case error::not_enough_space:
            return "not enough space";
        case error::allocation_failed:
            return "allocation failed";
        case error::protection_failed:
            return "protection failed";
        case error::unsupported_instruction:
            return "unsupported instruction";
        case error::modified:
            return "bytes modified";
        case error::not_found:
            return "not found";
        case error::already_hooked:
            return "already hooked";
        case error::os_error:
            return "os error";
        default:
            return "unknown";
        }
    }
}
