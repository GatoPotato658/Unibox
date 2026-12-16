#include <estra/estra.hpp>
#include "os.hpp"

#include "libc.hpp"

#if ESTRA_OS_WINDOWS
#include <windows.h>
#include <psapi.h>
#else
#include "sys_linux.hpp"
#endif

namespace estra
{
    namespace mem
    {
        static bool range_access(const void *address, usize size, u32 required)
        {
            if (!size)
                return true;
            const uptr begin = reinterpret_cast<uptr>(address);
            if (!begin || size > ~static_cast<uptr>(0) - begin)
                return false;
            const uptr end = begin + size;
            uptr current = begin;
            while (current < end)
            {
                detail::vm_region r;
                if (!detail::vm_query(reinterpret_cast<const void *>(current), r) || !r.allocated ||
                    !r.access || (r.access & required) != required)
                    return false;
                if (r.size > ~static_cast<uptr>(0) - r.base)
                    return false;
                const uptr next = r.base + r.size;
                if (current < r.base || next <= current)
                    return false;
                current = next < end ? next : end;
            }
            return true;
        }

        bool protect(void *address, usize size, u32 access, u32 *old_access)
        {
            return detail::vm_protect(address, size, access, old_access);
        }

        bool read(void *dst, const void *src, usize size)
        {
            if (!size)
                return true;
            if (!range_access(src, size, detail::va_r) || !range_access(dst, size, detail::va_w))
                return false;
            detail::memmove(dst, src, size);
            return true;
        }

        bool write(void *dst, const void *src, usize size)
        {
            if (!size)
                return true;
            if (!range_access(src, size, detail::va_r) || !range_access(dst, size, 0))
                return false;

            const uptr destination = reinterpret_cast<uptr>(dst);
            const uptr source = reinterpret_cast<uptr>(src);
            const bool backwards = destination > source && destination - source < size;
            usize completed = 0;
            while (completed < size)
            {
                const usize remaining = size - completed;
                const uptr point = backwards ? destination + remaining - 1 : destination + completed;
                detail::vm_region r;
                if (!detail::vm_query(reinterpret_cast<void *>(point), r) || !r.allocated || !r.access ||
                    r.size > ~static_cast<uptr>(0) - r.base)
                    return false;
                const uptr region_end = r.base + r.size;
                if (point < r.base || point >= region_end)
                    return false;
                const usize chunk =
                    backwards ? static_cast<usize>(point - (r.base > destination ? r.base : destination) + 1)
                              : static_cast<usize>((region_end - point) < remaining ? (region_end - point)
                                                                                    : remaining);
                const usize count = chunk < remaining ? chunk : remaining;
                const usize offset = backwards ? remaining - count : completed;
                void *target = reinterpret_cast<void *>(destination + offset);
                const void *origin = reinterpret_cast<const void *>(source + offset);
                u32 old_acc = 0;
                if (!detail::vm_protect(target, count, detail::va_rwx, &old_acc))
                    return false;
                detail::memmove(target, origin, count);
                const bool restored = detail::vm_protect(target, count, old_acc, nullptr);
                detail::icache_flush(target, count);
                if (!restored)
                    return false;
                completed += count;
            }
            return true;
        }

        void flush(void *address, usize size)
        {
            detail::icache_flush(address, size);
        }

        static u8 parse_nibble(char c)
        {
            if (c >= '0' && c <= '9')
                return static_cast<u8>(c - '0');
            if (c >= 'a' && c <= 'f')
                return static_cast<u8>(c - 'a' + 10);
            if (c >= 'A' && c <= 'F')
                return static_cast<u8>(c - 'A' + 10);
            return 0xFF;
        }

        uptr scan(const u8 *begin, usize size, const char *pattern)
        {
            if (!begin || !pattern)
                return 0;

            u8 pat[256];
            u8 mask[256];
            usize plen = 0;
            const char *p = pattern;

            while (*p)
            {
                while (*p == ' ' || *p == '\t' || *p == '\n')
                    ++p;
                if (!*p)
                    break;
                if (plen == 256)
                    return 0;
                const char first = *p++;
                const bool second_present = *p && *p != ' ' && *p != '\t' && *p != '\n';
                const char second = second_present ? *p++ : 0;
                const u8 hi = parse_nibble(first);
                const u8 lo = parse_nibble(second);
                if (first == '?' && (second == '?' || !second_present))
                {
                    mask[plen] = 0;
                    pat[plen++] = 0;
                }
                else if (first == '?' && lo != 0xFF)
                {
                    mask[plen] = 0x0F;
                    pat[plen++] = lo;
                }
                else if (hi != 0xFF && second == '?')
                {
                    mask[plen] = 0xF0;
                    pat[plen++] = static_cast<u8>(hi << 4);
                }
                else if (hi != 0xFF && !second_present)
                {
                    mask[plen] = 0xF0;
                    pat[plen++] = static_cast<u8>(hi << 4);
                }
                else if (hi != 0xFF && lo != 0xFF)
                {
                    mask[plen] = 0xFF;
                    pat[plen++] = static_cast<u8>((hi << 4) | lo);
                }
                else
                    return 0;
            }
            if (!plen || size < plen)
                return 0;

            const u8 first = pat[0];
            const u8 fmask = mask[0];
            for (usize i = 0; i <= size - plen; ++i)
            {
                if ((begin[i] & fmask) != (first & fmask))
                    continue;
                usize k = 1;
                for (; k < plen; ++k)
                    if ((begin[i + k] & mask[k]) != (pat[k] & mask[k]))
                        break;
                if (k == plen)
                    return reinterpret_cast<uptr>(begin + i);
            }
            return 0;
        }

        uptr scan_module(const void *module_base, const char *pattern)
        {
            const usize size = process::module_size(module_base);
            if (!size || !pattern)
                return 0;
            const uptr start = reinterpret_cast<uptr>(module_base);
            if (size > ~static_cast<uptr>(0) - start)
                return 0;
            const uptr end = start + size;
            uptr current = start;
            uptr readable_start = 0;
            while (current < end)
            {
                detail::vm_region r;
                if (!detail::vm_query(reinterpret_cast<void *>(current), r) ||
                    r.size > ~static_cast<uptr>(0) - r.base)
                    return 0;
                const uptr region_end = r.base + r.size;
                if (current < r.base || region_end <= current)
                    return 0;
                const uptr next = region_end < end ? region_end : end;
                if (r.allocated && (r.access & detail::va_r))
                {
                    if (!readable_start)
                        readable_start = current;
                }
                else if (readable_start)
                {
                    const uptr found =
                        scan(reinterpret_cast<const u8 *>(readable_start), current - readable_start, pattern);
                    if (found)
                        return found;
                    readable_start = 0;
                }
                current = next;
            }
            return readable_start
                       ? scan(reinterpret_cast<const u8 *>(readable_start), end - readable_start, pattern)
                       : 0;
        }

        uptr scan_module(const char *module_name, const char *pattern)
        {
            return scan_module(process::module_base(module_name), pattern);
        }
    }

    namespace process
    {
#if ESTRA_OS_WINDOWS
        void *module_base(const char *name)
        {
            return reinterpret_cast<void *>(GetModuleHandleA(name));
        }

        usize module_size(const void *module_base)
        {
            if (!module_base)
                return 0;
            const u8 *base = static_cast<const u8 *>(module_base);
            if (!mem::range_access(base, sizeof(IMAGE_DOS_HEADER), detail::va_r))
                return 0;
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
            if (dos->e_magic != IMAGE_DOS_SIGNATURE)
                return 0;
            if (dos->e_lfanew < 0 ||
                static_cast<usize>(dos->e_lfanew) > ~static_cast<usize>(0) - sizeof(IMAGE_NT_HEADERS))
                return 0;
            if (!mem::range_access(base, static_cast<usize>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS),
                                   detail::va_r))
                return 0;
            const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
            if (nt->Signature != IMAGE_NT_SIGNATURE)
                return 0;
            return nt->OptionalHeader.SizeOfImage;
        }
#else
        void *module_base(const char *name)
        {
            return detail::module_find(name);
        }

        usize module_size(const void *module_base)
        {
            if (!module_base)
                return 0;
            const u8 *base = static_cast<const u8 *>(module_base);
            if (!mem::range_access(base, sizeof(detail::elf_ehdr), detail::va_r))
                return 0;
            const auto *eh = reinterpret_cast<const detail::elf_ehdr *>(base);
            if (eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' ||
                eh->e_ident[3] != 'F')
                return 0;
            if (eh->e_ident[4] != (ESTRA_ARCH_X64 ? 2 : 1) || eh->e_phentsize != sizeof(detail::elf_phdr) ||
                !eh->e_phnum ||
                eh->e_phoff >
                    ~static_cast<usize>(0) - static_cast<usize>(eh->e_phnum) * sizeof(detail::elf_phdr))
                return 0;
            const usize headers =
                static_cast<usize>(eh->e_phoff) + static_cast<usize>(eh->e_phnum) * sizeof(detail::elf_phdr);
            if (!mem::range_access(base, headers, detail::va_r))
                return 0;
            const auto *ph = reinterpret_cast<const detail::elf_phdr *>(base + eh->e_phoff);
            usize first = ~static_cast<usize>(0);
            usize last = 0;
            for (int i = 0; i < eh->e_phnum; ++i)
            {
                if (ph[i].p_type != detail::pt_load)
                    continue;
                if (ph[i].p_vaddr > ~static_cast<usize>(0) - ph[i].p_memsz)
                    return 0;
                const usize end = ph[i].p_vaddr + ph[i].p_memsz;
                if (ph[i].p_vaddr < first)
                    first = ph[i].p_vaddr;
                if (end > last)
                    last = end;
            }
            return last > first ? last - first : 0;
        }
#endif
    }
}
