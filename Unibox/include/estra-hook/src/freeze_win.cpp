#include "os.hpp"

#if defined(_WIN32)

#include <windows.h>
#include <tlhelp32.h>

namespace estra::detail
{
    struct frozen_thread
    {
        HANDLE  handle;
        DWORD   id;
        CONTEXT ctx;
        bool    suspended;
    };

    constexpr usize max_threads = 1024;
    constexpr usize max_workers = 8;
    static frozen_thread g_threads[max_threads];
    static usize g_thread_count;
    static u32   g_freeze_depth;

    using nt_get_next_thread_fn = long( __stdcall * )( void *, void *, unsigned long, unsigned long, unsigned long, void ** );

    static nt_get_next_thread_fn resolve_next_thread( )
    {
        const HMODULE nt = GetModuleHandleA( "ntdll.dll" );
        if ( !nt ) return nullptr;
        return reinterpret_cast<nt_get_next_thread_fn>( GetProcAddress( nt, "NtGetNextThread" ) );
    }

    constexpr unsigned long thread_access = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION;

    static usize enumerate_threads( HANDLE *out, usize cap )
    {
        const DWORD self = GetCurrentThreadId( );
        usize count = 0;

        if ( const auto next_thread = resolve_next_thread( ) )
        {
            HANDLE cur = nullptr;
            bool   cur_owned_by_out = false;
            for ( ;; )
            {
                HANDLE nxt = nullptr;
                const long st = next_thread( GetCurrentProcess( ), cur, thread_access, 0, 0, &nxt );
                if ( cur && !cur_owned_by_out )
                    CloseHandle( cur );
                cur = nullptr;
                cur_owned_by_out = false;

                if ( st < 0 || !nxt ) break;
                if ( count >= cap ) { CloseHandle( nxt ); break; }

                cur = nxt;
                const DWORD tid = GetThreadId( nxt );
                if ( tid == self ) continue;
                out[count++] = nxt;
                cur_owned_by_out = true;
            }
            return count;
        }

        const DWORD pid = GetCurrentProcessId( );
        HANDLE snap = CreateToolhelp32Snapshot( TH32CS_SNAPTHREAD, 0 );
        if ( snap == INVALID_HANDLE_VALUE ) return 0;

        THREADENTRY32 te;
        te.dwSize = sizeof( te );
        for ( BOOL more = Thread32First( snap, &te ); more; more = Thread32Next( snap, &te ) )
        {
            if ( te.th32OwnerProcessID != pid || te.th32ThreadID == self ) continue;
            if ( count >= cap ) break;
            HANDLE h = OpenThread( thread_access, FALSE, te.th32ThreadID );
            if ( !h ) continue;
            out[count++] = h;
        }
        CloseHandle( snap );
        return count;
    }

    struct swarm_work
    {
        HANDLE        *handles;
        volatile long  next;
        volatile long  done;
        long           count;
        volatile long  entered;
        volatile long  spawned;
        void        ( *batch_fn )( void );
    };

    static swarm_work g_work;
    static HANDLE     g_handles[max_threads];
    static void    ( *g_batch_fn )( void );

    void freeze_set_batch( void ( *fn )( void ) )
    {
        g_batch_fn = fn;
    }

    void freeze_clear_batch( )
    {
        g_batch_fn = nullptr;
    }

    static DWORD WINAPI suspend_worker( void * )
    {
        InterlockedIncrement( &g_work.entered );
        while ( g_work.entered < g_work.spawned )
            SwitchToThread( );

        for ( ;; )
        {
            const long i = InterlockedIncrement( &g_work.next ) - 1;
            if ( i >= g_work.count ) break;

            HANDLE h = g_work.handles[i];
            frozen_thread &ft = g_threads[i];
            ft.handle = nullptr;
            ft.suspended = false;
            ft.id = GetThreadId( h );

            if ( SuspendThread( h ) == static_cast<DWORD>( -1 ) )
            {
                CloseHandle( h );
            }
            else
            {
                ft.ctx.ContextFlags = CONTEXT_CONTROL;
                if ( !GetThreadContext( h, &ft.ctx ) )
                {
                    ResumeThread( h );
                    CloseHandle( h );
                }
                else
                {
                    ft.handle = h;
                    ft.suspended = true;
                }
            }
            InterlockedIncrement( &g_work.done );
        }

        while ( g_work.done < g_work.count )
            SwitchToThread( );

        if ( g_work.batch_fn )
            g_work.batch_fn( );
        return 0;
    }

    static void resume_all( )
    {
        for ( usize i = 0; i < g_thread_count; ++i )
        {
            frozen_thread &ft = g_threads[i];
            if ( !ft.handle ) continue;
            if ( ft.suspended ) ResumeThread( ft.handle );
            CloseHandle( ft.handle );
            ft.handle = nullptr;
        }
    }

    static void swarm( DWORD ( WINAPI *fn )( void * ), long count )
    {
        g_work.next = 0;
        g_work.done = 0;
        g_work.count = count;
        g_work.entered = 0;
        g_work.batch_fn = g_batch_fn;

        if ( count <= 4 )
        {
            g_work.spawned = 1;
            fn( nullptr );
            return;
        }

        SYSTEM_INFO si;
        GetSystemInfo( &si );
        usize nw = static_cast<usize>( si.dwNumberOfProcessors ) / 2;
        if ( nw > max_workers ) nw = max_workers;
        if ( nw < 2 ) nw = 2;
        if ( static_cast<long>( nw ) > count / 4 ) nw = count / 4 + 1;

        g_work.spawned = static_cast<long>( nw );

        HANDLE workers[max_workers];
        usize spawned = 0;
        for ( usize i = 0; i < nw; ++i )
        {
            HANDLE h = CreateThread( nullptr, 0, fn, nullptr, 0, nullptr );
            if ( !h )
            {
                InterlockedDecrement( &g_work.spawned );
                continue;
            }
            workers[spawned++] = h;
        }
        if ( spawned == 0 )
        {
            g_work.spawned = 1;
            fn( nullptr );
            return;
        }
        WaitForMultipleObjects( static_cast<DWORD>( spawned ), workers, TRUE, INFINITE );
        for ( usize i = 0; i < spawned; ++i )
            CloseHandle( workers[i] );
    }

    freeze_guard::freeze_guard( )
    {
        if ( InterlockedIncrement( reinterpret_cast<volatile long *>( &g_freeze_depth ) ) == 1 )
        {
            g_work.handles = g_handles;
            g_thread_count = enumerate_threads( g_handles, max_threads );

            swarm( suspend_worker, static_cast<long>( g_thread_count ) );

            usize live = 0;
            for ( usize i = 0; i < g_thread_count; ++i )
            {
                if ( g_threads[i].handle )
                {
                    if ( live != i ) g_threads[live] = g_threads[i];
                    ++live;
                }
            }
            g_thread_count = live;
        }
        m_ok = true;
    }

    freeze_guard::~freeze_guard( )
    {
        if ( InterlockedDecrement( reinterpret_cast<volatile long *>( &g_freeze_depth ) ) == 0 )
        {
            resume_all( );
            g_thread_count = 0;
        }
    }

    bool freeze_guard::fixup_ip( const u8 *from_region, usize size, const ip_fixup *entries, usize count )
    {
        const uptr lo = reinterpret_cast<uptr>( from_region );
        const uptr hi = lo + size;

        for ( usize i = 0; i < g_thread_count; ++i )
        {
#if defined(_M_X64)
            uptr &ip = *reinterpret_cast<uptr *>( &g_threads[i].ctx.Rip );
#else
            uptr &ip = *reinterpret_cast<uptr *>( &g_threads[i].ctx.Eip );
#endif
            if ( ip < lo || ip >= hi ) continue;

            bool mapped = false;
            for ( usize e = 0; e < count; ++e )
            {
                if ( entries[e].from == ip )
                {
                    ip = entries[e].to;
                    if ( !SetThreadContext( g_threads[i].handle, &g_threads[i].ctx ) ) return false;
                    mapped = true;
                    break;
                }
            }
            if ( !mapped ) return false;
        }
        return true;
    }
}

#endif
