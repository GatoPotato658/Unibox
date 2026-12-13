#pragma once

namespace estra::detail
{
    using u8  = unsigned char;
    using u16 = unsigned short;
    using u32 = unsigned int;
    using u64 = unsigned long long;
    using i32 = signed int;
    using i64 = long long;
    using usize = decltype( sizeof( 0 ) );
    using uptr  = usize;

    constexpr u32 va_r  = 1;
    constexpr u32 va_w  = 2;
    constexpr u32 va_x  = 4;
    constexpr u32 va_rx  = va_r | va_x;
    constexpr u32 va_rwx = va_r | va_w | va_x;

    struct vm_region
    {
        uptr  base;
        usize size;
        u32   access;
        bool  allocated;
    };

    usize os_page_size( );
    usize os_granularity( );

    void *vm_alloc( void *hint, usize size, u32 access );
    void  vm_free( void *address, usize size );
    bool  vm_protect( void *address, usize size, u32 access, u32 *old_access = nullptr );
    bool  vm_query( const void *address, vm_region &region );

    void icache_flush( void *address, usize size );

    class spin_lock
    {
    public:
        void lock( );
        void unlock( );
        bool try_lock( );
    private:
        volatile u32 m_state{ 0 };
    };

    class scoped_lock
    {
    public:
        explicit scoped_lock( spin_lock &l ) : m_l( l ) { m_l.lock( ); }
        ~scoped_lock( ) { m_l.unlock( ); }
        scoped_lock( const scoped_lock & ) = delete;
        scoped_lock &operator=( const scoped_lock & ) = delete;
    private:
        spin_lock &m_l;
    };

    class freeze_guard
    {
    public:
        freeze_guard( );
        ~freeze_guard( );
        freeze_guard( const freeze_guard & ) = delete;
        freeze_guard &operator=( const freeze_guard & ) = delete;
        struct ip_fixup { uptr from; uptr to; };
        bool  fixup_ip( const u8 *from_region, usize size, const ip_fixup *entries, usize count );
        bool  ok( ) const { return m_ok; }
    private:
        bool   m_ok{ false };
        void  *m_state{ nullptr };
        usize  m_state_size{ 0 };
    };

    void freeze_set_batch( void ( *fn )( void ) );
    void freeze_clear_batch( );
}
