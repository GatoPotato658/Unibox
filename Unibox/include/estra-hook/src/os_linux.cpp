#include "os.hpp"

#if defined(__linux__)

#include "sys_linux.hpp"
#include "libc.hpp"

namespace estra::detail
{
    static int to_posix(u32 a)
    {
        int p = 0;
        if (a & va_r)
            p |= prot_r;
        if (a & va_w)
            p |= prot_w;
        if (a & va_x)
            p |= prot_x;
        return p;
    }

    usize os_page_size()
    {
        return 4096;
    }

    usize os_granularity()
    {
        return os_page_size();
    }

    void *vm_alloc(void *hint, usize size, u32 access)
    {
        if (!size || (reinterpret_cast<uptr>(hint) & (os_page_size() - 1)))
            return nullptr;
        const int flags = map_private | map_anonymous | (hint ? map_fixed_noreplace : 0);
        const long p = sys_call(nr_mmap, reinterpret_cast<long>(hint), size, to_posix(access), flags, -1, 0);
        if (p < 0 && p >= -4095)
            return nullptr;
        void *result = reinterpret_cast<void *>(p);
        if (!result || (hint && result != hint))
        {
            sys_call(nr_munmap, p, size);
            return nullptr;
        }
        return result;
    }

    void vm_free(void *address, usize size)
    {
        sys_call(nr_munmap, reinterpret_cast<long>(address), size);
    }

    bool vm_protect(void *address, usize size, u32 access, u32 *old_access)
    {
        if (!address || !size)
            return false;
        const usize page = os_page_size();
        const uptr raw = reinterpret_cast<uptr>(address);
        const uptr max_end = ~static_cast<uptr>(0) - (page - 1);
        if (raw > max_end || size > max_end - raw)
            return false;
        const uptr lo = raw & ~(page - 1);
        const uptr hi = (raw + size + page - 1) & ~(page - 1);
        u32 previous = 0;
        if (old_access)
        {
            vm_region r;
            if (!vm_query(address, r) || !r.allocated || lo < r.base || hi - r.base > r.size)
                return false;
            previous = r.access;
        }
        if (sys_call(nr_mprotect, static_cast<long>(lo), hi - lo, to_posix(access)) != 0)
            return false;
        if (old_access)
            *old_access = previous;
        return true;
    }

    usize maps_read(char *buf, usize cap)
    {
        const long fd = sys_call(nr_openat, at_fdcwd, reinterpret_cast<long>("/proc/self/maps"), o_rdonly);
        if (fd < 0)
            return 0;
        usize total = 0;
        while (total < cap - 1)
        {
            const long r = sys_call(nr_read, fd, reinterpret_cast<long>(buf + total), cap - 1 - total);
            if (r <= 0)
                break;
            total += static_cast<usize>(r);
        }
        sys_call(nr_close, fd);
        buf[total] = 0;
        return total;
    }

    usize maps_enumerate(map_entry *out, usize cap)
    {
        static char buf[192 * 1024];
        const usize n = maps_read(buf, sizeof(buf));
        if (!n)
            return 0;

        usize count = 0;
        const char *p = buf;
        while (*p && count < cap)
        {
            const char *cur = p;
            map_entry &e = out[count];
            e.lo = static_cast<uptr>(parse_hex(cur));
            if (*cur != '-')
            {
                while (*p && *p != '\n')
                    ++p;
                if (*p == '\n')
                    ++p;
                continue;
            }
            ++cur;
            e.hi = static_cast<uptr>(parse_hex(cur));
            while (*cur == ' ')
                ++cur;

            e.access = 0;
            if (cur[0] == 'r')
                e.access |= va_r;
            if (cur[1] == 'w')
                e.access |= va_w;
            if (cur[2] == 'x')
                e.access |= va_x;
            cur += 4;

            int fields = 0;
            while (*cur && *cur != '\n' && fields < 3)
            {
                while (*cur == ' ')
                    ++cur;
                while (*cur && *cur != ' ' && *cur != '\n')
                    ++cur;
                ++fields;
            }
            while (*cur == ' ')
                ++cur;

            usize plen = 0;
            while (cur[plen] && cur[plen] != '\n' && plen < sizeof(e.path) - 1)
                ++plen;
            for (usize i = 0; i < plen; ++i)
                e.path[i] = cur[i];
            e.path[plen] = 0;

            ++count;
            while (*p && *p != '\n')
                ++p;
            if (*p == '\n')
                ++p;
        }
        return count;
    }

    static uptr parse_map_address(const char *&p)
    {
        uptr value = 0;
        for (;; ++p)
        {
            const char c = *p;
            if (c >= '0' && c <= '9')
                value = (value << 4) | (c - '0');
            else if (c >= 'a' && c <= 'f')
                value = (value << 4) | (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                value = (value << 4) | (c - 'A' + 10);
            else
                return value;
        }
    }

    bool vm_query(const void *address, vm_region &region)
    {
        const uptr addr = reinterpret_cast<uptr>(address);
        const long fd = sys_call(nr_openat, at_fdcwd, reinterpret_cast<long>("/proc/self/maps"), o_rdonly);
        if (fd < 0)
            return false;

        char chunk[4096];
        char prefix[80];
        usize used = 0;
        bool result = false;
        for (;;)
        {
            const long n = sys_call(nr_read, fd, reinterpret_cast<long>(chunk), sizeof(chunk));
            if (n == -4)
                continue;
            if (n < 0)
            {
                sys_call(nr_close, fd);
                return false;
            }
            if (!n)
                break;
            for (long i = 0; i < n; ++i)
            {
                const char ch = chunk[i];
                if (ch != '\n')
                {
                    if (used < sizeof(prefix) - 1)
                        prefix[used++] = ch;
                    continue;
                }

                const usize length = used;
                prefix[used] = 0;
                used = 0;
                const char *cur = prefix;
                const uptr lo = parse_map_address(cur);
                if (*cur != '-')
                    continue;
                ++cur;
                const uptr hi = parse_map_address(cur);
                while (*cur == ' ')
                    ++cur;
                if (hi <= lo || prefix + length - cur < 4)
                    continue;
                if (addr >= lo && addr < hi)
                {
                    region.base = lo;
                    region.size = hi - lo;
                    region.access = 0;
                    if (cur[0] == 'r')
                        region.access |= va_r;
                    if (cur[1] == 'w')
                        region.access |= va_w;
                    if (cur[2] == 'x')
                        region.access |= va_x;
                    region.allocated = true;
                    result = true;
                    break;
                }
                if (addr < lo)
                {
                    region.base = addr;
                    region.size = lo - addr;
                    region.access = 0;
                    region.allocated = false;
                    result = true;
                    break;
                }
            }
            if (result)
                break;
        }

        sys_call(nr_close, fd);
        if (!result)
        {
            const uptr end = ~static_cast<uptr>(0);
            if (used || addr == end)
                return false;
            region.base = addr;
            region.size = end - addr;
            region.access = 0;
            region.allocated = false;
        }
        return true;
    }

    static bool parse_module_map(const char *line, module_info &module)
    {
        const char *cur = line;
        const uptr lo = parse_map_address(cur);
        if (*cur != '-')
            return false;
        ++cur;
        const uptr hi = parse_map_address(cur);
        if (hi <= lo || hi - lo < 4)
            return false;
        while (*cur == ' ')
            ++cur;
        if (cur[0] != 'r' || !cur[1] || !cur[2] || !cur[3])
            return false;
        cur += 4;
        while (*cur == ' ')
            ++cur;
        const char *offset_start = cur;
        const uptr offset = parse_map_address(cur);
        if (cur == offset_start || offset)
            return false;

        for (int field = 0; field < 2; ++field)
        {
            while (*cur == ' ')
                ++cur;
            if (!*cur)
                return false;
            while (*cur && *cur != ' ')
                ++cur;
        }
        while (*cur == ' ')
            ++cur;
        if (*cur != '/')
            return false;

        const u8 *base = reinterpret_cast<const u8 *>(lo);
        if (base[0] != 0x7F || base[1] != 'E' || base[2] != 'L' || base[3] != 'F')
            return false;

        module.base = lo;
        usize length = 0;
        while (cur[length] && length < sizeof(module.path) - 1)
        {
            module.path[length] = cur[length];
            ++length;
        }
        module.path[length] = 0;
        return true;
    }

    usize module_enumerate(module_info *out, usize cap)
    {
        if (!out || !cap)
            return 0;
        const long fd = sys_call(nr_openat, at_fdcwd, reinterpret_cast<long>("/proc/self/maps"), o_rdonly);
        if (fd < 0)
            return 0;

        char chunk[4096];
        char line[768];
        usize used = 0;
        usize count = 0;
        bool truncated = false;
        while (count < cap)
        {
            const long n = sys_call(nr_read, fd, reinterpret_cast<long>(chunk), sizeof(chunk));
            if (n == -4)
                continue;
            if (n <= 0)
                break;
            for (long i = 0; i < n; ++i)
            {
                if (chunk[i] != '\n')
                {
                    if (used < sizeof(line) - 1)
                        line[used++] = chunk[i];
                    else
                        truncated = true;
                    continue;
                }

                if (!truncated)
                {
                    line[used] = 0;
                    if (parse_module_map(line, out[count]) && ++count == cap)
                        break;
                }
                used = 0;
                truncated = false;
            }
        }

        sys_call(nr_close, fd);
        return count;
    }

    void *module_find(const char *name)
    {
        module_info mods[64];
        const usize n = module_enumerate(mods, 64);
        if (!n)
            return nullptr;

        if (!name || !*name)
        {
            char exe[256]{};
            const long r = sys_call(nr_readlinkat, at_fdcwd, reinterpret_cast<long>("/proc/self/exe"),
                                    reinterpret_cast<long>(exe), sizeof(exe) - 1);
            if (r > 0)
                exe[r] = 0;
            for (usize i = 0; i < n; ++i)
                if (r > 0 ? strcmp(mods[i].path, exe) == 0 : strstr(mods[i].path, ".so") == nullptr)
                    return reinterpret_cast<void *>(mods[i].base);
            return reinterpret_cast<void *>(mods[0].base);
        }

        for (usize i = 0; i < n; ++i)
            if (strstr(mods[i].path, name))
                return reinterpret_cast<void *>(mods[i].base);
        return nullptr;
    }

    void icache_flush(void *address, usize size)
    {
        __builtin___clear_cache(static_cast<char *>(address), static_cast<char *>(address) + size);
    }

    void spin_lock::lock()
    {
        while (!try_lock())
            sys_call(nr_sched_yield);
    }

    void spin_lock::unlock()
    {
        __atomic_store_n(&m_state, 0, __ATOMIC_RELEASE);
    }

    bool spin_lock::try_lock()
    {
        return __atomic_exchange_n(&m_state, 1, __ATOMIC_ACQUIRE) == 0;
    }
}

#endif
