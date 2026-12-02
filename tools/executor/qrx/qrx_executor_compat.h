/* Forced include (-include) for the Executor 2000 port and its Boost libraries on QRX OS One 64.
 * The AROS 64 SDK defines POSIX_FADV_* in <fcntl.h> but has no posix_fadvise(); the hint is
 * optional everywhere it is used, so it does nothing here. */
#ifndef QRX_EXECUTOR_COMPAT_H
#define QRX_EXECUTOR_COMPAT_H
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
static inline int posix_fadvise(int fd, off_t offset, off_t len, int advice)
{
    (void)fd; (void)offset; (void)len; (void)advice;
    return 0;
}
/* <termios.h> has no line control: a serial port that cannot send a break or stop the flow
 * reports failure (the Mac Serial Driver turns that into an error code). */
static inline int tcflow(int fd, int action) { (void)fd; (void)action; return -1; }
static inline int tcsendbreak(int fd, int duration) { (void)fd; (void)duration; return -1; }
#ifdef __cplusplus
}
#endif
#endif

/* libc++ 19 and later only define std::char_traits for the character types of the standard;
 * Executor keeps Mac strings (MacRoman, Pascal strings) in std::basic_string<unsigned char>. */
#ifdef __cplusplus
#include <version>
#endif
#if defined(__cplusplus) && defined(_LIBCPP_VERSION)
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <ios>
_LIBCPP_BEGIN_NAMESPACE_STD
template<>
struct char_traits<unsigned char>
{
    using char_type = unsigned char;
    using int_type = int;
    using off_type = streamoff;
    using pos_type = streampos;
    using state_type = mbstate_t;
    static constexpr void assign(char_type &a, const char_type &b) noexcept { a = b; }
    static constexpr bool eq(char_type a, char_type b) noexcept { return a == b; }
    static constexpr bool lt(char_type a, char_type b) noexcept { return a < b; }
    static constexpr int compare(const char_type *a, const char_type *b, size_t n) noexcept
    {
        for(; n; --n, ++a, ++b)
            if(*a != *b)
                return *a < *b ? -1 : 1;
        return 0;
    }
    static constexpr size_t length(const char_type *s) noexcept
    {
        size_t n = 0;
        while(s[n])
            ++n;
        return n;
    }
    static constexpr const char_type *find(const char_type *s, size_t n, const char_type &c) noexcept
    {
        for(; n; --n, ++s)
            if(*s == c)
                return s;
        return nullptr;
    }
    static constexpr char_type *move(char_type *d, const char_type *s, size_t n) noexcept
    {
        if(n == 0)
            return d;
        if(__builtin_is_constant_evaluated())
        {
            if(d < s)
                for(size_t i = 0; i < n; ++i) d[i] = s[i];
            else
                for(size_t i = n; i; --i) d[i - 1] = s[i - 1];
            return d;
        }
        return (char_type *)__builtin_memmove(d, s, n);
    }
    static constexpr char_type *copy(char_type *d, const char_type *s, size_t n) noexcept
    {
        for(size_t i = 0; i < n; ++i)
            d[i] = s[i];
        return d;
    }
    static constexpr char_type *assign(char_type *d, size_t n, char_type c) noexcept
    {
        for(size_t i = 0; i < n; ++i)
            d[i] = c;
        return d;
    }
    static constexpr int_type not_eof(int_type c) noexcept { return c == eof() ? 0 : c; }
    static constexpr char_type to_char_type(int_type c) noexcept { return (char_type)c; }
    static constexpr int_type to_int_type(char_type c) noexcept { return c; }
    static constexpr bool eq_int_type(int_type a, int_type b) noexcept { return a == b; }
    static constexpr int_type eof() noexcept { return -1; }
};
_LIBCPP_END_NAMESPACE_STD
#endif
