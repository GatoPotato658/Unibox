#include "os.hpp"

#if defined(_WIN32)

#include <windows.h>

namespace estra::detail
{
    static DWORD to_win( u32 a )
    {
        switch ( a )
        {
        case va_r:   return PAGE_READONLY;
        case va_w:   return PAGE_READWRITE;
        case va_r | va_w: return PAGE_READWRITE;
        case va_x:   return PAGE_EXECUTE;
        case va_rx:  return PAGE_EXECUTE_READ;
        case va_x | va_w: return PAGE_EXECUTE_READWRITE;
        case va_rwx: return PAGE_EXECUTE_READWRITE;
        default:     return PAGE_NOACCESS;
        }
    }

    static u32 from_win( DWORD p )
    {
        switch ( p & 0xFF )
        {
        case PAGE_READONLY:          return va_r;
        case PAGE_READWRITE:         return va_r | va_w;
        case PAGE_WRITECOPY:         return va_r | va_w;
        case PAGE_EXECUTE:           return va_x;
        case PAGE_EXECUTE_READ:      return va_rx;
        case PAGE_EXECUTE_READWRITE: return va_rwx;
        case PAGE_EXECUTE_WRITECOPY: return va_rwx;
        default:                     return 0;
        }
    }

    usize os_page_size( )
    {
        SYSTEM_INFO si;
        GetSystemInfo( &si );
        return si.dwPageSize;
    }

    usize os_granularity( )
    {
        SYSTEM_INFO si;
        GetSystemInfo( &si );
        return si.dwAllocationGranularity;
    }

    void *vm_alloc( void *hint, usize size, u32 access )
    {
        return VirtualAlloc( hint, size, MEM_COMMIT | MEM_RESERVE, to_win( access ) );
    }

    void vm_free( void *address, usize )
    {
        VirtualFree( address, 0, MEM_RELEASE );
    }

    bool vm_protect( void *address, usize size, u32 access, u32 *old_access )
    {
        DWORD old_p = 0;
        if ( !VirtualProtect( address, size, to_win( access ), &old_p ) ) return false;
        if ( old_access ) *old_access = from_win( old_p );
        return true;
    }

    bool vm_query( const void *address, vm_region &region )
    {
        MEMORY_BASIC_INFORMATION mbi;
        if ( !VirtualQuery( address, &mbi, sizeof( mbi ) ) ) return false;
        region.base      = reinterpret_cast<uptr>( mbi.BaseAddress );
        region.size      = mbi.RegionSize;
        region.access    = from_win( mbi.Protect );
        region.allocated = mbi.State == MEM_COMMIT;
        return true;
    }

    void icache_flush( void *address, usize size )
    {
        FlushInstructionCache( GetCurrentProcess( ), address, size );
    }

    void spin_lock::lock( )
    {
        while ( InterlockedCompareExchange( reinterpret_cast<volatile LONG *>( &m_state ), 1, 0 ) != 0 )
            YieldProcessor( );
    }

    void spin_lock::unlock( )
    {
        InterlockedExchange( reinterpret_cast<volatile LONG *>( &m_state ), 0 );
    }

    bool spin_lock::try_lock( )
    {
        return InterlockedCompareExchange( reinterpret_cast<volatile LONG *>( &m_state ), 1, 0 ) == 0;
    }
}

#endif
