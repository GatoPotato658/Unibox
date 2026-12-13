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
        bool protect( void *address, usize size, u32 access, u32 *old_access )
        {
            return detail::vm_protect( address, size, access, old_access );
        }

        bool read( void *dst, const void *src, usize size )
        {
            detail::vm_region r;
            if ( !detail::vm_query( src, r ) || !r.allocated || !( r.access & detail::va_r ) ) return false;
            detail::memcpy( dst, src, size );
            return true;
        }

        bool write( void *dst, const void *src, usize size )
        {
            u32 old_acc = 0;
            if ( !detail::vm_protect( dst, size, detail::va_rwx, &old_acc ) ) return false;
            detail::memcpy( dst, src, size );
            detail::vm_protect( dst, size, old_acc, nullptr );
            detail::icache_flush( dst, size );
            return true;
        }

        void flush( void *address, usize size )
        {
            detail::icache_flush( address, size );
        }

        static u8 parse_nibble( char c )
        {
            if ( c >= '0' && c <= '9' ) return static_cast<u8>( c - '0' );
            if ( c >= 'a' && c <= 'f' ) return static_cast<u8>( c - 'a' + 10 );
            if ( c >= 'A' && c <= 'F' ) return static_cast<u8>( c - 'A' + 10 );
            return 0xFF;
        }

        uptr scan( const u8 *begin, usize size, const char *pattern )
        {
            if ( !begin || !pattern ) return 0;

            u8 pat[256];
            u8 mask[256];
            usize plen = 0;
            const char *p = pattern;

            while ( *p && plen < 256 )
            {
                while ( *p == ' ' ) ++p;
                if ( !*p ) break;
                if ( *p == '?' )
                {
                    mask[plen] = 0;
                    pat[plen++] = 0;
                    ++p;
                    if ( *p == '?' ) ++p;
                }
                else
                {
                    const u8 hi = parse_nibble( p[0] );
                    const u8 lo = ( p[1] && p[1] != ' ' ) ? parse_nibble( p[1] ) : 0xFF;
                    if ( hi == 0xFF ) return 0;
                    if ( lo == 0xFF )
                    {
                        mask[plen] = 0xF0;
                        pat[plen++] = static_cast<u8>( hi << 4 );
                        ++p;
                    }
                    else
                    {
                        mask[plen] = 0xFF;
                        pat[plen++] = static_cast<u8>( ( hi << 4 ) | lo );
                        p += 2;
                    }
                }
            }
            if ( !plen || size < plen ) return 0;

            const u8 first = pat[0];
            const u8 fmask = mask[0];
            for ( usize i = 0; i + plen <= size; ++i )
            {
                if ( ( begin[i] & fmask ) != ( first & fmask ) ) continue;
                usize k = 1;
                for ( ; k < plen; ++k )
                    if ( ( begin[i + k] & mask[k] ) != ( pat[k] & mask[k] ) ) break;
                if ( k == plen ) return reinterpret_cast<uptr>( begin + i );
            }
            return 0;
        }

        uptr scan_module( const void *module_base, const char *pattern )
        {
            if ( !module_base ) return 0;
#if ESTRA_OS_WINDOWS
            const u8 *base = static_cast<const u8 *>( module_base );
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>( base );
            if ( dos->e_magic != IMAGE_DOS_SIGNATURE ) return 0;
            const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>( base + dos->e_lfanew );
            return scan( base, nt->OptionalHeader.SizeOfImage, pattern );
#else
            return scan( static_cast<const u8 *>( module_base ), process::module_size( module_base ), pattern );
#endif
        }

        uptr scan_module( const char *module_name, const char *pattern )
        {
            return scan_module( process::module_base( module_name ), pattern );
        }
    }

    namespace process
    {
#if ESTRA_OS_WINDOWS
        void *module_base( const char *name )
        {
            return reinterpret_cast<void *>( GetModuleHandleA( name ) );
        }

        usize module_size( const void *module_base )
        {
            if ( !module_base ) return 0;
            const u8 *base = static_cast<const u8 *>( module_base );
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>( base );
            if ( dos->e_magic != IMAGE_DOS_SIGNATURE ) return 0;
            const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>( base + dos->e_lfanew );
            return nt->OptionalHeader.SizeOfImage;
        }
#else
        void *module_base( const char *name )
        {
            return detail::module_find( name );
        }

        usize module_size( const void *module_base )
        {
            if ( !module_base ) return 0;
            const u8 *base = static_cast<const u8 *>( module_base );
            const auto *eh = reinterpret_cast<const detail::elf_ehdr *>( base );
            if ( eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F' )
                return 0;
            const auto *ph = reinterpret_cast<const detail::elf_phdr *>( base + eh->e_phoff );
            usize total = 0;
            for ( int i = 0; i < eh->e_phnum; ++i )
            {
                if ( ph[i].p_type != detail::pt_load ) continue;
                const usize end = ph[i].p_vaddr + ph[i].p_memsz;
                if ( end > total ) total = end;
            }
            return total;
        }
#endif
    }
}
