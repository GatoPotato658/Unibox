#include "os.hpp"

#if defined(_WIN32)

#include <windows.h>
#include <tlhelp32.h>
#include <processsnapshot.h>

namespace estra::detail
{
    struct frozen_thread
    {
        HANDLE handle;
        DWORD id;
        CONTEXT ctx;
        bool suspended;
    };

    constexpr usize max_threads = 1024;
    static frozen_thread g_threads[max_threads];
    static usize g_thread_count;
    static volatile long g_freeze_owner;
    static u32 g_freeze_depth;

    constexpr unsigned long thread_access =
        THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION;
    constexpr unsigned long enumeration_access = MAXIMUM_ALLOWED;
    constexpr long no_more_threads = static_cast<long>(0x8000001Au);
    using nt_get_next_thread_fn = long(__stdcall *)(HANDLE, HANDLE, unsigned long, unsigned long,
                                                    unsigned long, HANDLE *);

    static nt_get_next_thread_fn resolve_next_thread()
    {
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        if (!ntdll)
            return nullptr;
        return reinterpret_cast<nt_get_next_thread_fn>(GetProcAddress(ntdll, "NtGetNextThread"));
    }

    static bool matches_threads(HPSS snapshot, HPSSWALK marker)
    {
        const DWORD pid = GetCurrentProcessId();
        const DWORD self = GetCurrentThreadId();
        bool found[max_threads]{};
        bool found_self = false;
        usize matched = 0;
        PSS_THREAD_ENTRY entry;
        for (;;)
        {
            const DWORD status = PssWalkSnapshot(snapshot, PSS_WALK_THREADS, marker, &entry, sizeof(entry));
            if (status == ERROR_NO_MORE_ITEMS)
                return found_self && matched == g_thread_count;
            if (status != ERROR_SUCCESS || entry.ProcessId != pid)
                return false;
            if (entry.Flags & PSS_THREAD_FLAGS_TERMINATED)
                continue;
            if (entry.ThreadId == self)
            {
                if (found_self)
                    return false;
                found_self = true;
                continue;
            }

            if (matched == g_thread_count)
                return false;
            usize index = matched;
            if (g_threads[index].id != entry.ThreadId)
            {
                index = 0;
                while (index < g_thread_count && g_threads[index].id != entry.ThreadId)
                    ++index;
            }
            if (index == g_thread_count || found[index])
                return false;
            found[index] = true;
            ++matched;
        }
    }

    static bool verify_threads()
    {
        HPSS snapshot;
        if (PssCaptureSnapshot(GetCurrentProcess(), PSS_CAPTURE_THREADS, 0, &snapshot) != ERROR_SUCCESS)
            return false;

        HPSSWALK marker;
        bool verified = false;
        if (PssWalkMarkerCreate(nullptr, &marker) == ERROR_SUCCESS)
        {
            verified = matches_threads(snapshot, marker);
            PssWalkMarkerFree(marker);
        }
        PssFreeSnapshot(GetCurrentProcess(), snapshot);
        return verified;
    }

    static bool enumerate_threads_native(nt_get_next_thread_fn next)
    {
        const DWORD self = GetCurrentThreadId();
        const DWORD pid = GetCurrentProcessId();
        HANDLE previous = nullptr;

        for (;;)
        {
            HANDLE current = nullptr;
            const long status = next(GetCurrentProcess(), previous, enumeration_access, 0, 0, &current);
            if (previous)
                CloseHandle(previous);
            previous = nullptr;

            if (status == no_more_threads)
            {
                if (current)
                    CloseHandle(current);
                return !current;
            }
            if (status != 0 || !current)
            {
                if (current)
                    CloseHandle(current);
                return false;
            }

            const DWORD tid = GetThreadId(current);
            if (!tid || GetProcessIdOfThread(current) != pid)
            {
                CloseHandle(current);
                return false;
            }
            if (tid == self || WaitForSingleObject(current, 0) == WAIT_OBJECT_0)
            {
                previous = current;
                continue;
            }
            if (g_thread_count == max_threads)
            {
                CloseHandle(current);
                return false;
            }

            HANDLE h = OpenThread(thread_access, FALSE, tid);
            if (!h)
            {
                CloseHandle(current);
                return false;
            }
            if (GetThreadId(h) != tid || GetProcessIdOfThread(h) != pid)
            {
                CloseHandle(h);
                CloseHandle(current);
                return false;
            }
            frozen_thread &ft = g_threads[g_thread_count++];
            ft.handle = h;
            ft.id = tid;
            ft.suspended = false;
            previous = current;
        }
    }

    static bool enumerate_threads()
    {
        if (auto next = resolve_next_thread())
            return enumerate_threads_native(next);

        const DWORD self = GetCurrentThreadId();
        const DWORD pid = GetCurrentProcessId();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return false;

        THREADENTRY32 te;
        te.dwSize = sizeof(te);
        bool ok = false;
        for (BOOL more = Thread32First(snap, &te);; more = Thread32Next(snap, &te))
        {
            if (!more)
            {
                ok = GetLastError() == ERROR_NO_MORE_FILES;
                break;
            }
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == self)
                continue;
            if (g_thread_count == max_threads)
                break;
            HANDLE h = OpenThread(thread_access, FALSE, te.th32ThreadID);
            if (!h)
                break;
            if (GetProcessIdOfThread(h) != pid)
            {
                CloseHandle(h);
                break;
            }
            frozen_thread &ft = g_threads[g_thread_count++];
            ft.handle = h;
            ft.id = te.th32ThreadID;
            ft.suspended = false;
        }
        CloseHandle(snap);
        return ok;
    }

    static bool suspend_all()
    {
        for (usize i = 0; i < g_thread_count; ++i)
        {
            frozen_thread &ft = g_threads[i];
            if (SuspendThread(ft.handle) == static_cast<DWORD>(-1))
                return false;
            ft.suspended = true;
            ft.ctx.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(ft.handle, &ft.ctx))
                return false;
        }
        return true;
    }

    static void resume_all()
    {
        for (usize i = 0; i < g_thread_count; ++i)
        {
            frozen_thread &ft = g_threads[i];
            if (!ft.handle)
                continue;
            if (ft.suspended)
                ResumeThread(ft.handle);
            CloseHandle(ft.handle);
            ft.handle = nullptr;
        }
        g_thread_count = 0;
    }

    freeze_guard::freeze_guard()
    {
        const long self = static_cast<long>(GetCurrentThreadId());
        const long owner = InterlockedCompareExchange(&g_freeze_owner, self, 0);
        if (owner)
        {
            if (owner == self && g_freeze_depth)
            {
                ++g_freeze_depth;
                m_ok = true;
            }
            return;
        }

        constexpr unsigned max_attempts = 4;
        for (unsigned attempt = 0; attempt < max_attempts; ++attempt)
        {
            if (enumerate_threads() && verify_threads() && suspend_all())
            {
                g_freeze_depth = 1;
                m_ok = true;
                return;
            }
            resume_all();
            if (attempt + 1 < max_attempts)
                SwitchToThread();
        }
        InterlockedExchange(&g_freeze_owner, 0);
    }

    freeze_guard::~freeze_guard()
    {
        if (m_ok && --g_freeze_depth == 0)
        {
            resume_all();
            InterlockedExchange(&g_freeze_owner, 0);
        }
    }

    bool freeze_guard::fixup_ip(const u8 *from_region, usize size, const ip_fixup *entries, usize count)
    {
        if (!m_ok)
            return false;
        const uptr lo = reinterpret_cast<uptr>(from_region);
        if (size > ~static_cast<uptr>(0) - lo || (count && !entries))
            return false;
        const uptr hi = lo + size;
        usize indices[max_threads];
        uptr originals[max_threads];
        uptr replacements[max_threads];
        usize pending = 0;

        for (usize i = 0; i < g_thread_count; ++i)
        {
#if defined(_M_X64)
            const uptr ip = static_cast<uptr>(g_threads[i].ctx.Rip);
#else
            const uptr ip = static_cast<uptr>(g_threads[i].ctx.Eip);
#endif
            if (ip < lo || ip >= hi)
                continue;

            bool mapped = false;
            for (usize e = 0; e < count; ++e)
            {
                if (entries[e].from == ip)
                {
                    indices[pending] = i;
                    originals[pending] = ip;
                    replacements[pending] = entries[e].to;
                    ++pending;
                    mapped = true;
                    break;
                }
            }
            if (!mapped)
                return false;
        }

        for (usize i = 0; i < pending; ++i)
        {
            frozen_thread &ft = g_threads[indices[i]];
#if defined(_M_X64)
            ft.ctx.Rip = static_cast<DWORD64>(replacements[i]);
#else
            ft.ctx.Eip = static_cast<DWORD>(replacements[i]);
#endif
            if (!SetThreadContext(ft.handle, &ft.ctx))
            {
#if defined(_M_X64)
                ft.ctx.Rip = static_cast<DWORD64>(originals[i]);
#else
                ft.ctx.Eip = static_cast<DWORD>(originals[i]);
#endif
                for (usize j = i; j != 0;)
                {
                    --j;
                    frozen_thread &previous = g_threads[indices[j]];
#if defined(_M_X64)
                    previous.ctx.Rip = static_cast<DWORD64>(originals[j]);
#else
                    previous.ctx.Eip = static_cast<DWORD>(originals[j]);
#endif
                    SetThreadContext(previous.handle, &previous.ctx);
                }
                return false;
            }
        }
        return true;
    }
}

#endif
