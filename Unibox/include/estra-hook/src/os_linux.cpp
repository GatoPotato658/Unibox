#include "os.hpp"

#if defined(__linux__)

#include "sys_linux.hpp"
#include "libc.hpp"


namespace estra::detail
{
    static int to_posix( u32 a )
    {
        int p = 0;
        if ( a & va_r ) p |= prot_r;
        if ( a & va_w ) p |= prot_w;
        if ( a & va_x ) p |= prot_x;
        return p;
    }

    usize os_page_size( )
    {
        return 4096;
    }

    usize os_granularity( )
    {
        return os_page_size( );
    }

    void *vm_alloc( void *hint, usize size, u32 access )
    {
        const int flags = map_private | map_anonymous | ( hint ? map_fixed_noreplace : 0 );
        long p = sys_call( nr_mmap, reinterpret_cast<long>( hint ), size, to_posix( access ), flags, -1, 0 );
        if ( p < 0 && p > -4096 )
        {
            if ( !hint ) return nullptr;
            p = sys_call( nr_mmap, 0, size, to_posix( access ), map_private | map_anonymous, -1, 0 );
            if ( p < 0 && p > -4096 ) return nullptr;
        }
        return reinterpret_cast<void *>( p );
    }

    void vm_free( void *address, usize size )
    {
        sys_call( nr_munmap, reinterpret_cast<long>( address ), size );
    }

    bool vm_protect( void *address, usize size, u32 access, u32 *old_access )
    {
        if ( old_access )
        {
            vm_region r;
            if ( vm_query( address, r ) ) *old_access = r.access;
            else *old_access = va_rwx;
        }
        const usize page = os_page_size( );
        const uptr lo = reinterpret_cast<uptr>( address ) & ~( page - 1 );
        const uptr hi = ( reinterpret_cast<uptr>( address ) + size + page - 1 ) & ~( page - 1 );
        return sys_call( nr_mprotect, static_cast<long>( lo ), hi - lo, to_posix( access ) ) == 0;
    }

    usize maps_read( char *buf, usize cap )
    {
        const long fd = sys_call( nr_openat, at_fdcwd, reinterpret_cast<long>( "/proc/self/maps" ), o_rdonly );
        if ( fd < 0 ) return 0;
        usize total = 0;
        while ( total < cap - 1 )
        {
            const long r = sys_call( nr_read, fd, reinterpret_cast<long>( buf + total ), cap - 1 - total );
            if ( r <= 0 ) break;
            total += static_cast<usize>( r );
        }
        sys_call( nr_close, fd );
        buf[total] = 0;
        return total;
    }

    usize maps_enumerate( map_entry *out, usize cap )
    {
        static char buf[192 * 1024];
        const usize n = maps_read( buf, sizeof( buf ) );
        if ( !n ) return 0;

        usize count = 0;
        const char *p = buf;
        while ( *p && count < cap )
        {
            const char *cur = p;
            map_entry &e = out[count];
            e.lo = static_cast<uptr>( parse_hex( cur ) );
            if ( *cur != '-' ) { while ( *p && *p != '\n' ) ++p; if ( *p == '\n' ) ++p; continue; }
            ++cur;
            e.hi = static_cast<uptr>( parse_hex( cur ) );
            while ( *cur == ' ' ) ++cur;

            e.access = 0;
            if ( cur[0] == 'r' ) e.access |= va_r;
            if ( cur[1] == 'w' ) e.access |= va_w;
            if ( cur[2] == 'x' ) e.access |= va_x;
            cur += 4;

            int fields = 0;
            while ( *cur && *cur != '\n' && fields < 3 )
            {
                while ( *cur == ' ' ) ++cur;
                while ( *cur && *cur != ' ' && *cur != '\n' ) ++cur;
                ++fields;
            }
            while ( *cur == ' ' ) ++cur;

            usize plen = 0;
            while ( cur[plen] && cur[plen] != '\n' && plen < sizeof( e.path ) - 1 ) ++plen;
            for ( usize i = 0; i < plen; ++i ) e.path[i] = cur[i];
            e.path[plen] = 0;

            ++count;
            while ( *p && *p != '\n' ) ++p;
            if ( *p == '\n' ) ++p;
        }
        return count;
    }

    bool vm_query( const void *address, vm_region &region )
    {
        const uptr addr = reinterpret_cast<uptr>( address );

        static char buf[192 * 1024];
        const usize n = maps_read( buf, sizeof( buf ) );
        if ( !n ) return false;

        const char *p = buf;
        bool found = false;
        while ( *p )
        {
            const char *cur = p;
            const uptr lo = static_cast<uptr>( parse_hex( cur ) );
            if ( *cur != '-' ) { while ( *p && *p != '\n' ) ++p; if ( *p == '\n' ) ++p; continue; }
            ++cur;
            const uptr hi = static_cast<uptr>( parse_hex( cur ) );
            while ( *cur == ' ' ) ++cur;

            if ( addr >= lo && addr < hi )
            {
                region.base = lo;
                region.size = hi - lo;
                region.access = 0;
                if ( cur[0] == 'r' ) region.access |= va_r;
                if ( cur[1] == 'w' ) region.access |= va_w;
                if ( cur[2] == 'x' ) region.access |= va_x;
                region.allocated = true;
                found = true;
                break;
            }
            if ( addr < lo )
            {
                region.base = addr;
                region.size = lo - addr;
                region.access = 0;
                region.allocated = false;
                found = true;
                break;
            }
            while ( *p && *p != '\n' ) ++p;
            if ( *p == '\n' ) ++p;
        }

        if ( !found )
        {
            region.base = addr;
            region.size = os_page_size( );
            region.access = 0;
            region.allocated = false;
        }
        return true;
    }

    usize module_enumerate( module_info *out, usize cap )
    {
        static char buf[192 * 1024];
        const usize n = maps_read( buf, sizeof( buf ) );
        if ( !n ) return 0;

        usize count = 0;
        char last_path[256]{ };
        const char *p = buf;
        while ( *p && count < cap )
        {
            const char *cur = p;
            const uptr lo = static_cast<uptr>( parse_hex( cur ) );
            if ( *cur != '-' ) { while ( *p && *p != '\n' ) ++p; if ( *p == '\n' ) ++p; continue; }
            ++cur;
            parse_hex( cur );
            while ( *cur == ' ' ) ++cur;
            const bool exec = cur[2] == 'x';
            cur += 4;

            int fields = 0;
            while ( *cur && *cur != '\n' && fields < 3 )
            {
                while ( *cur == ' ' ) ++cur;
                while ( *cur && *cur != ' ' && *cur != '\n' ) ++cur;
                ++fields;
            }
            while ( *cur == ' ' ) ++cur;

            char path[256]{ };
            usize plen = 0;
            while ( cur[plen] && cur[plen] != '\n' && plen < sizeof( path ) - 1 ) ++plen;
            for ( usize i = 0; i < plen; ++i ) path[i] = cur[i];
            path[plen] = 0;

            if ( exec && plen && path[0] == '/' && strcmp( path, last_path ) != 0 )
            {
                const u8 *base = reinterpret_cast<const u8 *>( lo );
                if ( base[0] == 0x7F && base[1] == 'E' && base[2] == 'L' && base[3] == 'F' )
                {
                    module_info &m = out[count++];
                    m.base = lo;
                    for ( usize i = 0; i <= plen; ++i ) m.path[i] = path[i];
                    for ( usize i = 0; i <= plen; ++i ) last_path[i] = path[i];
                }
            }

            while ( *p && *p != '\n' ) ++p;
            if ( *p == '\n' ) ++p;
        }
        return count;
    }

    void *module_find( const char *name )
    {
        module_info mods[64];
        const usize n = module_enumerate( mods, 64 );
        if ( !n ) return nullptr;

        if ( !name || !*name )
        {
            char exe[256]{ };
            const long r = sys_call( nr_readlinkat, at_fdcwd, reinterpret_cast<long>( "/proc/self/exe" ),
                                     reinterpret_cast<long>( exe ), sizeof( exe ) - 1 );
            if ( r > 0 ) exe[r] = 0;
            for ( usize i = 0; i < n; ++i )
                if ( r > 0 ? strcmp( mods[i].path, exe ) == 0 : strstr( mods[i].path, ".so" ) == nullptr )
                    return reinterpret_cast<void *>( mods[i].base );
            return reinterpret_cast<void *>( mods[0].base );
        }

        for ( usize i = 0; i < n; ++i )
            if ( strstr( mods[i].path, name ) ) return reinterpret_cast<void *>( mods[i].base );
        return nullptr;
    }

    void icache_flush( void *address, usize size )
    {
        __builtin___clear_cache( static_cast<char *>( address ), static_cast<char *>( address ) + size );
    }

    void spin_lock::lock( )
    {
        while ( !try_lock( ) ) sys_call( nr_sched_yield );
    }

    void spin_lock::unlock( )
    {
        __atomic_store_n( &m_state, 0, __ATOMIC_RELEASE );
    }

    bool spin_lock::try_lock( )
    {
        return __atomic_exchange_n( &m_state, 1, __ATOMIC_ACQUIRE ) == 0;
    }
}

#endif
