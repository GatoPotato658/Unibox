#pragma once

#if defined(_M_X64) || defined(__x86_64__)
#define ESTRA_ARCH_X64 1
#define ESTRA_ARCH_X86 0
#elif defined(_M_IX86) || defined(__i386__)
#define ESTRA_ARCH_X64 0
#define ESTRA_ARCH_X86 1
#else
#error "estra-hook supports x86/x64 only"
#endif

#if defined(_WIN32)
#define ESTRA_OS_WINDOWS 1
#define ESTRA_OS_LINUX 0
#elif defined(__linux__)
#define ESTRA_OS_WINDOWS 0
#define ESTRA_OS_LINUX 1
#else
#error "estra-hook supports windows and linux only"
#endif

namespace estra
{
    using u8 = unsigned char;
    using u16 = unsigned short;
    using u32 = unsigned int;
    using u64 = unsigned long long;
    using i8 = signed char;
    using i16 = signed short;
    using i32 = signed int;
    using i64 = long long;
    using usize = decltype(sizeof(0));
    using uptr = usize;

    enum class error : u32
    {
        ok,
        invalid_argument,
        decode_failed,
        not_enough_space,
        allocation_failed,
        protection_failed,
        unsupported_instruction,
        modified,
        not_found,
        already_hooked,
        os_error,
    };

    enum hook_flag : u32
    {
        flag_none = 0,
        flag_start_disabled = 1u << 0,
        flag_no_freeze = 1u << 1,
        flag_no_follow = 1u << 2,
    };

    const char *error_text(error e);

    namespace detail
    {
        class freeze_guard;
    }

    class inline_hook
    {
    public:
        inline_hook() = default;
        inline_hook(const inline_hook &) = delete;
        inline_hook &operator=(const inline_hook &) = delete;
        inline_hook(inline_hook &&o) noexcept;
        inline_hook &operator=(inline_hook &&o) noexcept;
        ~inline_hook();

        static inline_hook create(void *target, void *destination, u32 flags = flag_none,
                                  error *err = nullptr);

        bool enable();
        bool disable();
        void reset();

        bool valid() const { return m_target != nullptr; }

        bool enabled() const { return m_enabled; }

        error last_error() const { return m_error; }

        void *target() const { return m_target; }

        void *destination() const { return m_destination; }

        void *trampoline() const { return m_trampoline; }

        usize patch_size() const { return m_patch_size; }

        const u8 *original_bytes(usize *count = nullptr) const;

        template <typename T> T original() const { return reinterpret_cast<T>(m_trampoline); }

        template <typename R, typename... A> R call(A... a) const { return original<R (*)(A...)>()(a...); }

        static inline_hook *registered_head();

        inline_hook *next_registered() { return m_next; }

        static usize disable_all();
        static usize enable_all();
        static void reset_all();

    private:
        bool set_enabled(bool enabling);
        bool write_patch(bool enabling, detail::freeze_guard *freeze);
        usize change_group(bool enabling, detail::freeze_guard *freeze, inline_hook *last);
        void release();
        void unlink_locked();
        void unlink();
        void link();
        bool build();
        static usize batch_locked(bool enabling);
        static usize batch_all(bool enabling);

        u8 *m_target{};
        u8 *m_destination{};
        u8 *m_trampoline{};
        usize m_trampoline_size{};
        usize m_patch_size{};
        u8 m_original[32]{};
        u8 m_boundary_map[32]{};
        u8 m_boundary_len[32]{};
        u8 m_boundary_count{};
        u32 m_flags{};
        bool m_enabled{};
        bool m_abs_jump{};
        error m_error{error::ok};
        inline_hook *m_next{};
        inline_hook *m_prev{};
    };

#if ESTRA_ARCH_X64
    struct mid_context
    {
        u64 rip;
        u64 xmm[16][2];
        u64 r15, r14, r13, r12, r11, r10, r9, r8;
        u64 rdi, rsi, rbp, rbx, rdx, rcx, rax;
        u64 rflags;

        uptr ip() const { return rip; }
    };
#elif ESTRA_ARCH_X86
    struct mid_context
    {
        u32 eip;
        u32 xmm[8][4];
        u32 edi, esi, ebp, esp, ebx, edx, ecx, eax;
        u32 eflags;

        uptr ip() const { return eip; }
    };
#endif

    using mid_hook_fn = void (*)(mid_context &ctx);

    class mid_hook
    {
    public:
        mid_hook() = default;
        mid_hook(const mid_hook &) = delete;
        mid_hook &operator=(const mid_hook &) = delete;
        mid_hook(mid_hook &&o) noexcept;
        mid_hook &operator=(mid_hook &&o) noexcept;
        ~mid_hook();

        static mid_hook create(void *target, mid_hook_fn handler, u32 flags = flag_none,
                               error *err = nullptr);

        bool enable();
        bool disable();
        void reset();

        bool valid() const { return m_impl != nullptr; }

        bool enabled() const;

        error last_error() const { return m_error; }

    private:
        bool set_enabled(bool enabling);
        void *m_impl{};
        error m_error{error::ok};
    };

    class call_hook
    {
    public:
        call_hook() = default;
        call_hook(const call_hook &) = delete;
        call_hook &operator=(const call_hook &) = delete;
        call_hook(call_hook &&o) noexcept;
        call_hook &operator=(call_hook &&o) noexcept;
        ~call_hook();

        static call_hook create(void *call_site, void *destination, u32 flags = flag_none,
                                error *err = nullptr);

        bool enable();
        bool disable();
        void reset();

        bool valid() const { return m_site != nullptr; }

        error last_error() const { return m_error; }

        template <typename T> T original() const { return reinterpret_cast<T>(m_original_callee); }

        void *site() const { return m_site; }

    private:
        u8 *m_site{};
        void *m_destination{};
        void *m_original_callee{};
        u8 m_saved[16]{};
        u8 m_saved_len{};
        u8 *m_stub{};
        bool m_enabled{};
        error m_error{error::ok};
    };

    class iat_hook
    {
    public:
        iat_hook() = default;
        iat_hook(const iat_hook &) = delete;
        iat_hook &operator=(const iat_hook &) = delete;
        iat_hook(iat_hook &&o) noexcept;
        iat_hook &operator=(iat_hook &&o) noexcept;
        ~iat_hook();

#if ESTRA_OS_WINDOWS
        static iat_hook create(void *module, const char *dll_name, const char *function_name,
                               void *destination, error *err = nullptr);
        static iat_hook create(void *module, const char *dll_name, u16 ordinal, void *destination,
                               error *err = nullptr);
#elif ESTRA_OS_LINUX
        static iat_hook create(void *module, const char *function_name, void *destination,
                               error *err = nullptr);
#endif

        bool enable();
        bool disable();
        void reset();

        bool valid() const { return m_slot != nullptr; }

        error last_error() const { return m_error; }

        template <typename T> T original() const { return reinterpret_cast<T>(m_original); }

    private:
        void **m_slot{};
        void *m_original{};
        void *m_destination{};
        bool m_enabled{};
        error m_error{error::ok};
    };

    class vmt_hook
    {
    public:
        vmt_hook() = default;
        vmt_hook(const vmt_hook &) = delete;
        vmt_hook &operator=(const vmt_hook &) = delete;
        vmt_hook(vmt_hook &&o) noexcept;
        vmt_hook &operator=(vmt_hook &&o) noexcept;
        ~vmt_hook();

        static vmt_hook create(void *object, usize count = 0, error *err = nullptr);

        bool apply(void *object);
        void remove(void *object);
        void reset();

        bool valid() const { return m_shadow != nullptr; }

        error last_error() const { return m_error; }

        usize method_count() const { return m_count; }

        void **shadow() const { return m_shadow; }

        void **live() const { return m_live; }

        bool swap(usize index, void *destination);
        void *entry(usize index) const;

        template <typename T> T original(usize index) const
        {
            return reinterpret_cast<T>(index < m_count ? m_live[index] : nullptr);
        }

    private:
        void **m_shadow{};
        void **m_live{};
        usize m_count{};
        void **m_applied{};
        usize m_applied_n{};
        usize m_applied_cap{};
        error m_error{error::ok};
    };

    class vmt_entry_hook
    {
    public:
        vmt_entry_hook() = default;
        vmt_entry_hook(const vmt_entry_hook &) = delete;
        vmt_entry_hook &operator=(const vmt_entry_hook &) = delete;
        vmt_entry_hook(vmt_entry_hook &&o) noexcept;
        vmt_entry_hook &operator=(vmt_entry_hook &&o) noexcept;
        ~vmt_entry_hook();

        static vmt_entry_hook create(void *object, usize index, void *destination, error *err = nullptr);

        bool enable();
        bool disable();
        void reset();

        bool valid() const { return m_slot != nullptr; }

        error last_error() const { return m_error; }

        template <typename T> T original() const { return reinterpret_cast<T>(m_original); }

    private:
        void **m_slot{};
        void *m_original{};
        void *m_destination{};
        bool m_enabled{};
        error m_error{error::ok};
    };

    class byte_patch
    {
    public:
        byte_patch() = default;
        byte_patch(const byte_patch &) = delete;
        byte_patch &operator=(const byte_patch &) = delete;
        byte_patch(byte_patch &&o) noexcept;
        byte_patch &operator=(byte_patch &&o) noexcept;
        ~byte_patch();

        static byte_patch create(void *target, const void *bytes, usize size, error *err = nullptr);
        static byte_patch create_nop(void *target, usize size, error *err = nullptr);

        bool enable();
        bool disable();
        void reset();

        bool valid() const { return m_target != nullptr; }

        bool enabled() const { return m_enabled; }

        error last_error() const { return m_error; }

    private:
        bool set_enabled(bool enabling);
        u8 *m_target{};
        u8 *m_saved{};
        u8 *m_patch{};
        usize m_size{};
        bool m_enabled{};
        error m_error{error::ok};
    };

    namespace mem
    {
        uptr scan(const u8 *begin, usize size, const char *pattern);
        uptr scan_module(const void *module_base, const char *pattern);
        uptr scan_module(const char *module_name, const char *pattern);

        bool protect(void *address, usize size, u32 access, u32 *old_access = nullptr);
        bool read(void *dst, const void *src, usize size);
        bool write(void *dst, const void *src, usize size);
        void flush(void *address, usize size);

        constexpr u32 access_r = 1;
        constexpr u32 access_w = 2;
        constexpr u32 access_x = 4;
        constexpr u32 access_rw = access_r | access_w;
        constexpr u32 access_rx = access_r | access_x;
        constexpr u32 access_rwx = access_r | access_w | access_x;
    }

    namespace process
    {
        void *module_base(const char *name);
        usize module_size(const void *module_base);
    }
}
