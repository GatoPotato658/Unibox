#include "os.hpp"

#if defined(__linux__)

#include "sys_linux.hpp"
#include "libc.hpp"

__asm__( ".globl estra_sig_restorer\n"
         ".hidden estra_sig_restorer\n"
         "estra_sig_restorer:\n"
#if defined(__x86_64__)
         "    mov $15, %rax\n"
         "    syscall\n"
#else
         "    mov $173, %eax\n"
         "    int $0x80\n"
#endif
);

extern "C" void estra_sig_restorer( );

namespace estra::detail
{
    constexpr usize max_threads = 1024;

    struct parked_thread
    {
        long  tid;
        void *ctx;
    };

    static parked_thread g_parked[max_threads];
    static volatile usize g_parked_count{ };
    static volatile usize g_release_count{ };
    static volatile u32   g_release_flag{ };
    static bool           g_handler_installed;
    static volatile u32   g_freeze_depth;
    static void        ( *g_batch_fn )( void );

    constexpr usize max_workers = 8;

    struct batch_worker
    {
        volatile i32 ctid;
        void        *stack;
    };
    static batch_worker g_workers[max_workers];

    void freeze_set_batch( void ( *fn )( void ) )
    {
        g_batch_fn = fn;
    }

    void freeze_clear_batch( )
    {
        g_batch_fn = nullptr;
    }

    static usize cpu_count( )
    {
        u8 mask[128]{ };
        const long r = sys_call( nr_sched_getaffinity, 0, sizeof( mask ), reinterpret_cast<long>( mask ) );
        usize n = 0;
        if ( r > 0 )
            for ( long i = 0; i < r; ++i )
                for ( u8 b = mask[i]; b; b >>= 1 )
                    n += b & 1;
        return n ? n : 4;
    }

    static void spawn_batch_workers( )
    {
        constexpr usize stack_size = 128 * 1024;
        constexpr u64 cflags = clone_vm | clone_fs | clone_files | clone_sighand |
                               clone_thread | clone_sysvsem | clone_parent_settid |
                               clone_child_cleartid;

        usize want = cpu_count( ) / 2;
        if ( want > max_workers ) want = max_workers;
        if ( want < 2 ) want = 2;

        usize spawned = 0;
        for ( usize i = 0; i < want; ++i )
        {
            void *st = reinterpret_cast<void *>( sys_call( nr_mmap, 0, stack_size,
                                                           prot_r | prot_w,
                                                           map_private | map_anonymous, -1, 0 ) );
            if ( reinterpret_cast<long>( st ) < 0 ) break;

            g_workers[spawned].stack = st;
            g_workers[spawned].ctid = -1;
            u8 *top = static_cast<u8 *>( st ) + stack_size;
#if ESTRA_ARCH_X64
            const long pid = sys_call( nr_clone, static_cast<long>( cflags ),
                                       reinterpret_cast<long>( top ),
                                       reinterpret_cast<long>( &g_workers[spawned].ctid ),
                                       reinterpret_cast<long>( &g_workers[spawned].ctid ), 0 );
#else
            const long pid = sys_call( nr_clone, static_cast<long>( cflags ),
                                       reinterpret_cast<long>( top ),
                                       reinterpret_cast<long>( &g_workers[spawned].ctid ), 0,
                                       reinterpret_cast<long>( &g_workers[spawned].ctid ) );
#endif
            if ( pid == 0 )
            {
                g_batch_fn( );
                sys_call( nr_exit, 0 );
                for ( ;; ) { }
            }
            if ( pid < 0 )
            {
                sys_call( nr_munmap, reinterpret_cast<long>( st ), stack_size );
                break;
            }
            ++spawned;
        }

        for ( usize i = 0; i < spawned; ++i )
        {
            for ( ;; )
            {
                const i32 v = __atomic_load_n( &g_workers[i].ctid, __ATOMIC_ACQUIRE );
                if ( v == 0 ) break;
                sys_call( nr_futex, reinterpret_cast<long>( &g_workers[i].ctid ),
                          futex_wait | futex_private, v, 0, 0, 0 );
            }
            sys_call( nr_munmap, reinterpret_cast<long>( g_workers[i].stack ), stack_size );
            g_workers[i].stack = nullptr;
        }
    }

    static long self_tid( )
    {
        return sys_call( nr_gettid );
    }

    static void park_handler( int, void *, void *u )
    {
        const usize idx = __atomic_fetch_add( &g_parked_count, 1, __ATOMIC_ACQ_REL );
        if ( idx < max_threads )
        {
            g_parked[idx].tid = self_tid( );
            g_parked[idx].ctx = u;
        }
        while ( !__atomic_load_n( &g_release_flag, __ATOMIC_ACQUIRE ) )
#if defined(__x86_64__) || defined(__i386__)
            __asm__ volatile( "pause" ::: "memory" );
#else
            ;
#endif
        __atomic_fetch_add( &g_release_count, 1, __ATOMIC_ACQ_REL );
    }

    static void install_handler( )
    {
        if ( g_handler_installed ) return;
        kernel_sigaction sa{ };
        sa.handler  = &park_handler;
        sa.flags    = sa_siginfo | sa_restart | sa_restorer;
        sa.restorer = &estra_sig_restorer;
        sa.mask     = 0;
        sys_call( nr_rt_sigaction, sig_urg, reinterpret_cast<long>( &sa ), 0, 8 );
        g_handler_installed = true;
    }

    freeze_guard::freeze_guard( )
    {
        install_handler( );

        if ( __atomic_fetch_add( &g_freeze_depth, 1, __ATOMIC_ACQ_REL ) != 0 )
        {
            m_ok = true;
            return;
        }

        __atomic_store_n( &g_parked_count, 0, __ATOMIC_RELEASE );
        __atomic_store_n( &g_release_count, 0, __ATOMIC_RELEASE );
        __atomic_store_n( &g_release_flag, 0, __ATOMIC_RELEASE );

        const long self = self_tid( );
        const long pid  = sys_call( nr_getpid );

        const long fd = sys_call( nr_openat, at_fdcwd, reinterpret_cast<long>( "/proc/self/task" ),
                                  o_rdonly | o_directory );
        if ( fd < 0 )
        {
            m_ok = true;
            return;
        }

        long tids[max_threads];
        usize ntids = 0;
        char  buf[4096];
        for ( ;; )
        {
            const long r = sys_call( nr_getdents64, fd, reinterpret_cast<long>( buf ), sizeof( buf ) );
            if ( r <= 0 ) break;
            usize off = 0;
            while ( off < static_cast<usize>( r ) )
            {
                const linux_dirent *ent = reinterpret_cast<const linux_dirent *>( buf + off );
                off += ent->reclen;
                const char *np = ent->name;
                const long tid = parse_dec( np );
                if ( tid <= 0 || tid == self ) continue;
                if ( ntids < max_threads ) tids[ntids++] = tid;
            }
        }
        sys_call( nr_close, fd );

        const usize wanted = ntids;
        for ( usize i = 0; i < ntids; ++i )
            sys_call( nr_tgkill, pid, tids[i], sig_urg );

        const long spin = 4000000;
        for ( long s = 0; s < spin && __atomic_load_n( &g_parked_count, __ATOMIC_ACQUIRE ) < wanted; ++s )
            ;

        if ( g_batch_fn )
            spawn_batch_workers( );

        m_ok = true;
    }

    freeze_guard::~freeze_guard( )
    {
        if ( __atomic_sub_fetch( &g_freeze_depth, 1, __ATOMIC_ACQ_REL ) != 0 ) return;

        const usize n = __atomic_load_n( &g_parked_count, __ATOMIC_ACQUIRE );
        __atomic_store_n( &g_release_flag, 1, __ATOMIC_RELEASE );
        while ( __atomic_load_n( &g_release_count, __ATOMIC_ACQUIRE ) < n )
            sys_call( nr_sched_yield );
        __atomic_store_n( &g_release_flag, 0, __ATOMIC_RELEASE );
        __atomic_store_n( &g_parked_count, 0, __ATOMIC_RELEASE );
    }

    bool freeze_guard::fixup_ip( const u8 *from_region, usize size, const ip_fixup *entries, usize count )
    {
        const uptr lo = reinterpret_cast<uptr>( from_region );
        const uptr hi = lo + size;
        const usize n = __atomic_load_n( &g_parked_count, __ATOMIC_ACQUIRE );

        for ( usize i = 0; i < n && i < max_threads; ++i )
        {
            void *ctx = g_parked[i].ctx;
            if ( !ctx ) continue;

#if defined(__x86_64__)
            u64 &ip_ref = reinterpret_cast<ucontext64 *>( ctx )->uc_mcontext.gregs[greg_rip];
            const uptr ip = static_cast<uptr>( ip_ref );
#else
            u32 &ip32 = reinterpret_cast<ucontext32 *>( ctx )->uc_mcontext.gregs[greg_eip];
            uptr ip = ip32;
#endif
            if ( ip < lo || ip >= hi ) continue;

            bool mapped = false;
            for ( usize e = 0; e < count; ++e )
            {
                if ( entries[e].from == ip )
                {
                    const uptr ni = entries[e].to;
#if defined(__x86_64__)
                    ip_ref = ni;
#else
                    ip32 = static_cast<u32>( ni );
#endif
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
