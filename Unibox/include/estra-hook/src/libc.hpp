#pragma once

#include "os.hpp"

namespace estra::detail
{
    inline void *memcpy(void *dst, const void *src, usize n)
    {
        u8 *d = static_cast<u8 *>(dst);
        const u8 *s = static_cast<const u8 *>(src);
        for (usize i = 0; i < n; ++i)
            d[i] = s[i];
        return dst;
    }

    inline void *memmove(void *dst, const void *src, usize n)
    {
        u8 *d = static_cast<u8 *>(dst);
        const u8 *s = static_cast<const u8 *>(src);
        if (reinterpret_cast<uptr>(d) > reinterpret_cast<uptr>(s) &&
            reinterpret_cast<uptr>(d) - reinterpret_cast<uptr>(s) < n)
        {
            for (usize i = n; i != 0; --i)
                d[i - 1] = s[i - 1];
        }
        else
        {
            for (usize i = 0; i < n; ++i)
                d[i] = s[i];
        }
        return dst;
    }

    inline void *memset(void *dst, int v, usize n)
    {
        u8 *d = static_cast<u8 *>(dst);
        const u8 b = static_cast<u8>(v);
        for (usize i = 0; i < n; ++i)
            d[i] = b;
        return dst;
    }

    inline int memcmp(const void *a, const void *b, usize n)
    {
        const u8 *x = static_cast<const u8 *>(a);
        const u8 *y = static_cast<const u8 *>(b);
        for (usize i = 0; i < n; ++i)
            if (x[i] != y[i])
                return x[i] < y[i] ? -1 : 1;
        return 0;
    }

    inline usize strlen(const char *s)
    {
        usize n = 0;
        while (s[n])
            ++n;
        return n;
    }

    inline int strcmp(const char *a, const char *b)
    {
        while (*a && *a == *b)
        {
            ++a;
            ++b;
        }
        return static_cast<u8>(*a) - static_cast<u8>(*b);
    }

    inline const char *strstr(const char *h, const char *n)
    {
        if (!*n)
            return h;
        const usize nl = strlen(n);
        for (; *h; ++h)
        {
            usize i = 0;
            while (i < nl && h[i] == n[i])
                ++i;
            if (i == nl)
                return h;
        }
        return nullptr;
    }

    inline const char *strrchr(const char *s, int c)
    {
        const char *last = nullptr;
        const char needle = static_cast<char>(c);
        do
        {
            if (*s == needle)
                last = s;
        } while (*s++);
        return last;
    }
}
