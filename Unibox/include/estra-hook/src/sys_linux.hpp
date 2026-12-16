#pragma once

#include <estra/estra.hpp>
#include "os.hpp"

#if defined(__linux__)

namespace estra::detail
{
    struct elf64_ehdr
    {
        u8 e_ident[16];
        u16 e_type, e_machine;
        u32 e_version;
        u64 e_entry, e_phoff, e_shoff;
        u32 e_flags;
        u16 e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
    };

    struct elf64_phdr
    {
        u32 p_type, p_flags;
        u64 p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
    };

    struct elf64_dyn
    {
        i64 d_tag;

        union
        {
            u64 d_val;
            u64 d_ptr;
        } d_un;
    };

    struct elf64_sym
    {
        u32 st_name;
        u8 st_info, st_other;
        u16 st_shndx;
        u64 st_value, st_size;
    };

    struct elf64_rela
    {
        u64 r_offset, r_info;
        i64 r_addend;
    };

    struct elf64_rel
    {
        u64 r_offset, r_info;
    };

    struct elf32_ehdr
    {
        u8 e_ident[16];
        u16 e_type, e_machine;
        u32 e_version;
        u32 e_entry, e_phoff, e_shoff;
        u32 e_flags;
        u16 e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
    };

    struct elf32_phdr
    {
        u32 p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align;
    };

    struct elf32_dyn
    {
        i32 d_tag;

        union
        {
            u32 d_val;
            u32 d_ptr;
        } d_un;
    };

    struct elf32_sym
    {
        u32 st_name, st_value, st_size;
        u8 st_info, st_other;
        u16 st_shndx;
    };

    struct elf32_rela
    {
        u32 r_offset, r_info;
        i32 r_addend;
    };

    struct elf32_rel
    {
        u32 r_offset, r_info;
    };

    inline constexpr u32 pt_load{1};
    inline constexpr u32 pt_dynamic{2};

    inline constexpr i64 dt_null{0};
    inline constexpr i64 dt_pltrelsz{2};
    inline constexpr i64 dt_pltgotsz{3};
    inline constexpr i64 dt_strtab{5};
    inline constexpr i64 dt_symtab{6};
    inline constexpr i64 dt_rela{7};
    inline constexpr i64 dt_rel{17};
    inline constexpr i64 dt_jmprel{23};
    inline constexpr i64 dt_pltrel{20};
    inline constexpr i64 dt_rela_tag{7};

#if ESTRA_ARCH_X64
    using elf_ehdr = elf64_ehdr;
    using elf_phdr = elf64_phdr;
    using elf_dyn = elf64_dyn;
    using elf_sym = elf64_sym;
    using elf_rela = elf64_rela;
    using elf_rel = elf64_rel;

    inline usize elf_r_sym(u64 info)
    {
        return info >> 32;
    }
#else
    using elf_ehdr = elf32_ehdr;
    using elf_phdr = elf32_phdr;
    using elf_dyn = elf32_dyn;
    using elf_sym = elf32_sym;
    using elf_rela = elf32_rela;
    using elf_rel = elf32_rel;

    inline usize elf_r_sym(u64 info)
    {
        return static_cast<u32>(info) >> 8;
    }
#endif

#if ESTRA_ARCH_X64
    inline constexpr long nr_read{0};
    inline constexpr long nr_close{3};
    inline constexpr long nr_mmap{9};
    inline constexpr long nr_mprotect{10};
    inline constexpr long nr_munmap{11};
    inline constexpr long nr_rt_sigaction{13};
    inline constexpr long nr_rt_sigreturn{15};
    inline constexpr long nr_sched_yield{24};
    inline constexpr long nr_getpid{39};
    inline constexpr long nr_clone{56};
    inline constexpr long nr_exit{60};
    inline constexpr long nr_tgkill{234};
    inline constexpr long nr_gettid{186};
    inline constexpr long nr_futex{202};
    inline constexpr long nr_sched_getaffinity{204};
    inline constexpr long nr_getdents64{217};
    inline constexpr long nr_openat{257};
    inline constexpr long nr_readlinkat{267};
#else
    inline constexpr long nr_read{3};
    inline constexpr long nr_close{6};
    inline constexpr long nr_mmap{192};
    inline constexpr long nr_mprotect{125};
    inline constexpr long nr_munmap{91};
    inline constexpr long nr_rt_sigaction{174};
    inline constexpr long nr_rt_sigreturn{173};
    inline constexpr long nr_sched_yield{158};
    inline constexpr long nr_getpid{20};
    inline constexpr long nr_clone{120};
    inline constexpr long nr_exit{1};
    inline constexpr long nr_tgkill{270};
    inline constexpr long nr_gettid{224};
    inline constexpr long nr_futex{240};
    inline constexpr long nr_sched_getaffinity{242};
    inline constexpr long nr_getdents64{220};
    inline constexpr long nr_openat{295};
    inline constexpr long nr_readlinkat{305};
#endif

    inline constexpr u64 clone_vm{0x00000100};
    inline constexpr u64 clone_fs{0x00000200};
    inline constexpr u64 clone_files{0x00000400};
    inline constexpr u64 clone_sighand{0x00000800};
    inline constexpr u64 clone_thread{0x00010000};
    inline constexpr u64 clone_sysvsem{0x00040000};
    inline constexpr u64 clone_parent_settid{0x00100000};
    inline constexpr u64 clone_child_cleartid{0x00200000};

    inline constexpr long futex_wait{0};
    inline constexpr long futex_private{128};

    inline long sys_call(long n, long a1 = 0, long a2 = 0, long a3 = 0, long a4 = 0, long a5 = 0, long a6 = 0)
    {
#if ESTRA_ARCH_X64
        long r;
        register long r10 __asm__("r10") = a4;
        register long r8 __asm__("r8") = a5;
        register long r9 __asm__("r9") = a6;
        __asm__ volatile("syscall"
                         : "=a"(r)
                         : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
                         : "rcx", "r11", "memory");
        return r;
#else
        long r;
        __asm__ volatile("pushl %%ebp\n\t"
                         "movl %7, %%ebp\n\t"
                         "int $0x80\n\t"
                         "popl %%ebp"
                         : "=a"(r)
                         : "a"(n), "b"(a1), "c"(a2), "d"(a3), "S"(a4), "D"(a5), "m"(a6)
                         : "memory");
        return r;
#endif
    }

    inline constexpr int prot_r{1};
    inline constexpr int prot_w{2};
    inline constexpr int prot_x{4};
    inline constexpr int map_private{0x02};
    inline constexpr int map_anonymous{0x20};
    inline constexpr int map_fixed_noreplace{0x100000};
    inline constexpr int o_rdonly{0};
    inline constexpr int o_directory{0200000};
    inline constexpr int at_fdcwd{-100};

    inline constexpr int sig_urg{23};
    inline constexpr u64 sa_siginfo{0x00000004ull};
    inline constexpr u64 sa_restorer{0x04000000ull};
    inline constexpr u64 sa_restart{0x10000000ull};

    struct linux_dirent
    {
        u64 ino;
        i64 off;
        u16 reclen;
        u8 type;
        char name[1];
    };

    struct kernel_sigaction
    {
        void (*handler)(int, void *, void *);
        uptr flags;
        void (*restorer)();
        uptr mask;
    };

    struct ucontext64
    {
        u64 uc_flags;
        void *uc_link;

        struct
        {
            void *ss_sp;
            i32 ss_flags;
            usize ss_size;
        } uc_stack;

        struct
        {
            u64 gregs[23];
            void *fpregs;
            u64 _rsv[8];
        } uc_mcontext;
    };

    struct ucontext32
    {
        u32 uc_flags;
        void *uc_link;

        struct
        {
            void *ss_sp;
            i32 ss_flags;
            usize ss_size;
        } uc_stack;

        struct
        {
            u32 gregs[19];
            void *fpregs;
            u32 oldmask;
            u32 cr2;
        } uc_mcontext;
    };

    inline constexpr usize greg_rip{16};
    inline constexpr usize greg_eip{14};

    inline uptr parse_hex(const char *&p)
    {
        uptr v = 0;
        while (*p)
        {
            const char c = *p;
            int d;
            if (c >= '0' && c <= '9')
                d = c - '0';
            else if (c >= 'a' && c <= 'f')
                d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F')
                d = c - 'A' + 10;
            else
                break;
            v = (v << 4) | static_cast<uptr>(d);
            ++p;
        }
        return v;
    }

    inline long parse_dec(const char *&p)
    {
        long v = 0;
        while (*p >= '0' && *p <= '9')
        {
            v = v * 10 + (*p - '0');
            ++p;
        }
        return v;
    }

    usize maps_read(char *buf, usize cap);

    struct map_entry
    {
        uptr lo, hi;
        u32 access;
        char path[256];
    };

    usize maps_enumerate(map_entry *out, usize cap);

    struct module_info
    {
        uptr base;
        char path[256];
    };

    usize module_enumerate(module_info *out, usize cap);
    void *module_find(const char *name);
}
#endif
