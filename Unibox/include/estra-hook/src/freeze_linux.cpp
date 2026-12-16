#include "os.hpp"

#if defined(__linux__)

#include "sys_linux.hpp"

__asm__(".pushsection .text,\"ax\",@progbits\n"
        ".globl estra_sig_restorer\n"
        ".hidden estra_sig_restorer\n"
        "estra_sig_restorer:\n"
#if defined(__x86_64__)
        "    mov $15, %rax\n"
        "    syscall\n"
#else
        "    mov $173, %eax\n"
        "    int $0x80\n"
#endif
        ".popsection\n");

extern "C" void estra_sig_restorer();

namespace estra::detail
{
    constexpr usize max_threads = 1024;

    constexpr u32 gate_open = 0x80000000u;
    constexpr i64 park_timeout_ns = 250000000;
    constexpr usize short_spin = 128;
#if ESTRA_ARCH_X64
    constexpr long nr_clock_gettime_local = 228;
#else
    constexpr long nr_clock_gettime_local = 265;
#endif

    struct parked_thread
    {
        long tid;
        void *ctx;
        u32 ready;
    };

    struct signal_action
    {
        void (*handler)(int, void *, void *);
        uptr flags;
        void (*restorer)();
        u64 mask;
    };

    static parked_thread g_parked[max_threads];
    static usize g_count;
    static u32 g_gate;
    static long g_owner;
    static usize g_freeze_depth;
    static bool g_ready;
    static signal_action g_saved_action;
    static bool g_installed;

    static long self_tid()
    {
        return sys_call(nr_gettid);
    }

    static i64 monotonic_ns()
    {
        struct
        {
            long sec, nsec;
        } ts{};

        if (sys_call(nr_clock_gettime_local, 1, reinterpret_cast<long>(&ts)) != 0)
            return -1;
        return static_cast<i64>(ts.sec) * 1000000000 + ts.nsec;
    }

    static bool before_deadline(i64 deadline)
    {
        const i64 now = monotonic_ns();
        return now >= 0 && now < deadline;
    }

    static void pause_cpu()
    {
        __asm__ volatile("pause" ::: "memory");
    }

    static void park_handler(int, void *, void *u)
    {
        u32 gate = __atomic_load_n(&g_gate, __ATOMIC_ACQUIRE);
        do
        {
            if (!(gate & gate_open))
                return;
        } while (!__atomic_compare_exchange_n(&g_gate, &gate, gate + 1, false, __ATOMIC_ACQ_REL,
                                              __ATOMIC_ACQUIRE));

        const long tid = self_tid();
        for (usize i = 0; i < g_count; ++i)
        {
            if (g_parked[i].tid != tid)
                continue;
            g_parked[i].ctx = u;
            __atomic_store_n(&g_parked[i].ready, 1, __ATOMIC_RELEASE);
            usize spins = 0;

            const struct
            {
                long sec, nsec;
            } timeout{0, 10000000};

            while ((gate = __atomic_load_n(&g_gate, __ATOMIC_ACQUIRE)) & gate_open)
            {
                if (spins++ < short_spin)
                {
                    pause_cpu();
                    continue;
                }
                sys_call(nr_futex, reinterpret_cast<long>(&g_gate), futex_wait | futex_private, gate,
                         reinterpret_cast<long>(&timeout));
            }
            break;
        }
        __atomic_fetch_sub(&g_gate, 1, __ATOMIC_ACQ_REL);
    }

    static void restore_handler()
    {
        if (!g_installed)
            return;
        signal_action current{};
        if (sys_call(nr_rt_sigaction, sig_urg, 0, reinterpret_cast<long>(&current), 8) != 0)
            return;
        if (current.handler != &park_handler ||
            sys_call(nr_rt_sigaction, sig_urg, reinterpret_cast<long>(&g_saved_action), 0, 8) == 0)
            g_installed = false;
    }

    static bool install_handler()
    {
        signal_action old{};
        if (sys_call(nr_rt_sigaction, sig_urg, 0, reinterpret_cast<long>(&old), 8) != 0)
            return false;
        if (old.handler == &park_handler)
            return g_installed;
        g_installed = false;
        if (reinterpret_cast<uptr>(old.handler) > 1)
            return false;

        signal_action sa{};
        sa.handler = &park_handler;
        sa.flags = sa_siginfo | sa_restart | sa_restorer;
        sa.restorer = &estra_sig_restorer;
        sa.mask = ~u64{0};
        if (sys_call(nr_rt_sigaction, sig_urg, reinterpret_cast<long>(&sa),
                     reinterpret_cast<long>(&g_saved_action), 8) != 0)
            return false;
        g_installed = true;
        if (reinterpret_cast<uptr>(g_saved_action.handler) <= 1)
            return true;
        restore_handler();
        return false;
    }

    static bool enumerate_threads(long self, long *tids, usize &count)
    {
        count = 0;
        const long fd =
            sys_call(nr_openat, at_fdcwd, reinterpret_cast<long>("/proc/self/task"), o_rdonly | o_directory);
        if (fd < 0)
            return false;

        bool ok = true;
        alignas(8) char buf[4096];
        while (ok)
        {
            const long r = sys_call(nr_getdents64, fd, reinterpret_cast<long>(buf), sizeof(buf));
            if (r == -4)
                continue;
            if (r < 0)
            {
                ok = false;
                break;
            }
            if (r == 0)
                break;
            usize off = 0;
            while (off < static_cast<usize>(r))
            {
                if (static_cast<usize>(r) - off < 20)
                {
                    ok = false;
                    break;
                }
                const linux_dirent *ent = reinterpret_cast<const linux_dirent *>(buf + off);
                if (ent->reclen < 20 || ent->reclen > static_cast<usize>(r) - off)
                {
                    ok = false;
                    break;
                }
                const char *name = buf + off + 19;
                off += ent->reclen;
                long tid = 0;
                if (name[0] == '.')
                    continue;
                bool terminated = false;
                for (usize j = 0; j < static_cast<usize>(ent->reclen) - 19; ++j)
                {
                    const char c = name[j];
                    if (c == 0)
                    {
                        terminated = true;
                        break;
                    }
                    if (c < '0' || c > '9')
                    {
                        ok = false;
                        break;
                    }
                    if (tid > (2147483647L - (c - '0')) / 10)
                    {
                        ok = false;
                        break;
                    }
                    tid = tid * 10 + c - '0';
                }
                if (!ok || !terminated || tid <= 0)
                {
                    ok = false;
                    break;
                }
                if (tid == self)
                    continue;
                if (count == max_threads)
                {
                    ok = false;
                    break;
                }
                tids[count++] = tid;
            }
        }
        sys_call(nr_close, fd);
        return ok;
    }

    static void release_threads()
    {
        g_ready = false;
        if (__atomic_fetch_and(&g_gate, ~gate_open, __ATOMIC_ACQ_REL))
        {
            sys_call(nr_futex, reinterpret_cast<long>(&g_gate), 1 | futex_private, 2147483647);
            const i64 start = monotonic_ns();
            usize spins = 0;
            while (__atomic_load_n(&g_gate, __ATOMIC_ACQUIRE) != 0)
            {
                if (++spins < short_spin)
                {
                    pause_cpu();
                    continue;
                }
                spins = 0;
                if (start < 0 || !before_deadline(start + park_timeout_ns))
                    break;
                sys_call(nr_sched_yield);
            }
        }
        restore_handler();
    }

    static bool park_threads(long self)
    {
        if (__atomic_load_n(&g_gate, __ATOMIC_ACQUIRE) != 0)
            return false;

        long tids[max_threads];
        usize count = 0;
        if (!enumerate_threads(self, tids, count))
            return false;
        if (count == 0)
            return true;
        if (!install_handler())
            return false;

        const long pid = sys_call(nr_getpid);
        const i64 start = monotonic_ns();
        if (pid <= 0 || start < 0)
            return false;

        g_count = count;
        for (usize i = 0; i < count; ++i)
            g_parked[i] = {tids[i], nullptr, 0};

        __atomic_store_n(&g_gate, gate_open, __ATOMIC_RELEASE);
        for (usize i = 0; i < count; ++i)
            if (sys_call(nr_tgkill, pid, tids[i], sig_urg) != 0)
                return false;

        for (usize i = 0; i < count; ++i)
        {
            usize spins = 0;
            while (!__atomic_load_n(&g_parked[i].ready, __ATOMIC_ACQUIRE))
            {
                if (++spins < short_spin)
                {
                    pause_cpu();
                    continue;
                }
                spins = 0;
                if (!before_deadline(start + park_timeout_ns))
                    return false;
                sys_call(nr_sched_yield);
            }
        }

        usize current = 0;
        if (!enumerate_threads(self, tids, current) || current != count)
            return false;
        for (usize i = 0; i < current; ++i)
        {
            if (g_parked[i].tid == tids[i])
                continue;
            bool found = false;
            for (usize j = 0; j < count; ++j)
                if (g_parked[j].tid == tids[i])
                {
                    found = true;
                    break;
                }
            if (!found)
                return false;
        }
        return true;
    }

    freeze_guard::freeze_guard()
    {
        const long self = self_tid();
        if (self <= 0)
            return;
        long expected = 0;
        if (!__atomic_compare_exchange_n(&g_owner, &expected, self, false, __ATOMIC_ACQ_REL,
                                         __ATOMIC_ACQUIRE))
        {
            if (expected != self || !g_ready)
                return;
            ++g_freeze_depth;
            m_ok = true;
            return;
        }

        g_freeze_depth = 1;
        g_ready = false;
        if (__atomic_load_n(&g_gate, __ATOMIC_ACQUIRE) == 0)
            g_count = 0;
        if (!park_threads(self))
        {
            release_threads();
            g_freeze_depth = 0;
            __atomic_store_n(&g_owner, 0, __ATOMIC_RELEASE);
            return;
        }

        g_ready = true;
        m_ok = true;
    }

    freeze_guard::~freeze_guard()
    {
        if (!m_ok || --g_freeze_depth != 0)
            return;
        release_threads();
        __atomic_store_n(&g_owner, 0, __ATOMIC_RELEASE);
    }

    bool freeze_guard::fixup_ip(const u8 *from_region, usize size, const ip_fixup *entries, usize count)
    {
        if (!m_ok || (count && !entries))
            return false;
        const uptr lo = reinterpret_cast<uptr>(from_region);
        if (size > ~lo)
            return false;
        const uptr hi = lo + size;
        for (usize pass = 0; pass < 2; ++pass)
        {
            for (usize i = 0; i < g_count; ++i)
            {
                void *ctx = g_parked[i].ctx;
                if (!ctx)
                    return false;

#if defined(__x86_64__)
                auto &ip_ref = reinterpret_cast<ucontext64 *>(ctx)->uc_mcontext.gregs[greg_rip];
#else
                auto &ip_ref = reinterpret_cast<ucontext32 *>(ctx)->uc_mcontext.gregs[greg_eip];
#endif
                const uptr ip = static_cast<uptr>(ip_ref);
                if (ip < lo || ip >= hi)
                    continue;

                usize e = 0;
                for (; e < count; ++e)
                {
                    if (entries[e].from == ip)
                        break;
                }
                if (e == count)
                    return false;
                if (pass)
                    ip_ref = entries[e].to;
            }
        }
        return true;
    }

}

#endif
