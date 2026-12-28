// cx.h: what the C that cx generates needs. Written by cx next to that C; the same for every program.
// A failed check prints where in the Cx source it failed, then calls abort().
#ifndef CX_H
#define CX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <limits.h>

// The widths of the types, in bits (C23 has these in limits.h and stdint.h; C11 doesn't)
#define CX_WIDTH(T) ((int)(sizeof(T) * CHAR_BIT))
#ifndef PTRDIFF_WIDTH
#define PTRDIFF_WIDTH CX_WIDTH(ptrdiff_t)
#endif
#ifndef SIZE_WIDTH
#define SIZE_WIDTH CX_WIDTH(size_t)
#endif
#ifndef SHRT_WIDTH
#define SHRT_WIDTH CX_WIDTH(short)
#define USHRT_WIDTH CX_WIDTH(unsigned short)
#define INT_WIDTH CX_WIDTH(int)
#define UINT_WIDTH CX_WIDTH(unsigned)
#define LONG_WIDTH CX_WIDTH(long)
#define ULONG_WIDTH CX_WIDTH(unsigned long)
#define LLONG_WIDTH CX_WIDTH(long long)
#define ULLONG_WIDTH CX_WIDTH(unsigned long long)
#endif

_Noreturn static inline void cx_fail(char const* const where, char const* const what)
{
    fflush(stdout); // what the program printed so far stays
    fprintf(stderr, "%s: %s\n", where, what);
    fflush(stderr);
    abort();
}

// Where the checker proved control never gets (the end of a function that loops forever)
_Noreturn static inline void cx_unreachable(void)
{
    abort();
}

// Arithmetic, checked: overflow, division by zero, a shift by the width or more (an unsigned shift drops the bits
// it shifts out, as in C; a signed one is checked as a multiplication), and +% -% *% wrapping on purpose. MINIMUM and
// MAXIMUM are T's limits.
#define CX_CHECKED(T, NAME, BITS, MINIMUM, MAXIMUM)                                                                                          \
    static inline T cx_add_##NAME(T const left, T const right, char const* const where)                                                      \
    {                                                                                                                                        \
        T result = 0;                                                                                                                        \
        if (__builtin_add_overflow(left, right, &result))                                                                                    \
        {                                                                                                                                    \
            cx_fail(where, "overflow");                                                                                                      \
        }                                                                                                                                    \
        return result;                                                                                                                       \
    }                                                                                                                                        \
    static inline T cx_subtract_##NAME(T const left, T const right, char const* const where)                                                 \
    {                                                                                                                                        \
        T result = 0;                                                                                                                        \
        if (__builtin_sub_overflow(left, right, &result))                                                                                    \
        {                                                                                                                                    \
            cx_fail(where, "overflow");                                                                                                      \
        }                                                                                                                                    \
        return result;                                                                                                                       \
    }                                                                                                                                        \
    static inline T cx_multiply_##NAME(T const left, T const right, char const* const where)                                                 \
    {                                                                                                                                        \
        T result = 0;                                                                                                                        \
        if (__builtin_mul_overflow(left, right, &result))                                                                                    \
        {                                                                                                                                    \
            cx_fail(where, "overflow");                                                                                                      \
        }                                                                                                                                    \
        return result;                                                                                                                       \
    }                                                                                                                                        \
    static inline T cx_divide_##NAME(T const left, T const right, char const* const where)                                                   \
    {                                                                                                                                        \
        if (right == 0)                                                                                                                      \
        {                                                                                                                                    \
            cx_fail(where, "division by zero");                                                                                              \
        }                                                                                                                                    \
        if (MINIMUM < 0 && left == MINIMUM && right == (T) - 1)                                                                              \
        {                                                                                                                                    \
            cx_fail(where, "overflow");                                                                                                      \
        }                                                                                                                                    \
        return (T)(left / right);                                                                                                            \
    }                                                                                                                                        \
    static inline T cx_remainder_##NAME(T const left, T const right, char const* const where)                                                \
    {                                                                                                                                        \
        if (right == 0)                                                                                                                      \
        {                                                                                                                                    \
            cx_fail(where, "division by zero");                                                                                              \
        }                                                                                                                                    \
        if (MINIMUM < 0 && right == (T) - 1)                                                                                                 \
        {                                                                                                                                    \
            return 0;                                                                                                                        \
        }                                                                                                                                    \
        return (T)(left % right);                                                                                                            \
    }                                                                                                                                        \
    static inline T cx_add_wrapping_##NAME(T const left, T const right)                                                                      \
    {                                                                                                                                        \
        return (T)((unsigned long long)left + (unsigned long long)right);                                                                    \
    }                                                                                                                                        \
    static inline T cx_subtract_wrapping_##NAME(T const left, T const right)                                                                 \
    {                                                                                                                                        \
        return (T)((unsigned long long)left - (unsigned long long)right);                                                                    \
    }                                                                                                                                        \
    static inline T cx_multiply_wrapping_##NAME(T const left, T const right)                                                                 \
    {                                                                                                                                        \
        return (T)((unsigned long long)left * (unsigned long long)right);                                                                    \
    }                                                                                                                                        \
    static inline T cx_negate_##NAME(T const value, char const* const where)                                                                 \
    {                                                                                                                                        \
        T result = 0;                                                                                                                        \
        if (__builtin_sub_overflow((T)0, value, &result))                                                                                    \
        {                                                                                                                                    \
            cx_fail(where, "overflow");                                                                                                      \
        }                                                                                                                                    \
        return result;                                                                                                                       \
    }                                                                                                                                        \
    static inline T cx_shift_left_##NAME(T const value, long long const amount, char const* const where)                                     \
    {                                                                                                                                        \
        if (amount < 0 || amount >= BITS)                                                                                                    \
        {                                                                                                                                    \
            cx_fail(where, "shift by the width or more");                                                                                    \
        }                                                                                                                                    \
        if (MINIMUM < 0 && (value > (T)(MAXIMUM >> amount) || value < (T)(MINIMUM >> amount)))                                               \
        {                                                                                                                                    \
            cx_fail(where, "overflow");                                                                                                      \
        }                                                                                                                                    \
        return (T)((unsigned long long)value << amount);                                                                                     \
    }                                                                                                                                        \
    static inline T cx_shift_right_##NAME(T const value, long long const amount, char const* const where)                                    \
    {                                                                                                                                        \
        if (amount < 0 || amount >= BITS)                                                                                                    \
        {                                                                                                                                    \
            cx_fail(where, "shift by the width or more");                                                                                    \
        }                                                                                                                                    \
        return (T)(value >> amount);                                                                                                         \
    }                                                                                                                                        \
    static inline T cx_as_##NAME##_from_signed(long long const value, char const* const where)                                               \
    {                                                                                                                                        \
        bool const fits = value < 0 ? MINIMUM < 0 && value >= (long long)MINIMUM : (unsigned long long)value <= (unsigned long long)MAXIMUM; \
        if (!fits)                                                                                                                           \
        {                                                                                                                                    \
            cx_fail(where, "doesn't fit in " #NAME);                                                                                         \
        }                                                                                                                                    \
        return (T)value;                                                                                                                     \
    }                                                                                                                                        \
    static inline T cx_as_##NAME##_from_unsigned(unsigned long long const value, char const* const where)                                    \
    {                                                                                                                                        \
        if (value > (unsigned long long)MAXIMUM)                                                                                             \
        {                                                                                                                                    \
            cx_fail(where, "doesn't fit in " #NAME);                                                                                         \
        }                                                                                                                                    \
        return (T)value;                                                                                                                     \
    }                                                                                                                                        \
    static inline T cx_as_##NAME##_from_float(double const value, char const* const where)                                                   \
    {                                                                                                                                        \
        bool const fits = (value > (double)MINIMUM - 1.0 || value == (double)MINIMUM) && value < (double)MAXIMUM + 1.0;                      \
        if (!fits)                                                                                                                           \
        {                                                                                                                                    \
            cx_fail(where, "doesn't fit in " #NAME);                                                                                         \
        }                                                                                                                                    \
        return (T)value;                                                                                                                     \
    }

CX_CHECKED(int8_t, i8, 8, INT8_MIN, INT8_MAX)
CX_CHECKED(int16_t, i16, 16, INT16_MIN, INT16_MAX)
CX_CHECKED(int32_t, i32, 32, INT32_MIN, INT32_MAX)
CX_CHECKED(int64_t, i64, 64, INT64_MIN, INT64_MAX)
CX_CHECKED(uint8_t, u8, 8, 0, UINT8_MAX)
CX_CHECKED(uint16_t, u16, 16, 0, UINT16_MAX)
CX_CHECKED(uint32_t, u32, 32, 0, UINT32_MAX)
CX_CHECKED(uint64_t, u64, 64, 0, UINT64_MAX)
CX_CHECKED(ptrdiff_t, isize, PTRDIFF_WIDTH, PTRDIFF_MIN, PTRDIFF_MAX)
CX_CHECKED(size_t, usize, SIZE_WIDTH, 0, SIZE_MAX)
CX_CHECKED(char, c_char, CHAR_BIT, CHAR_MIN, CHAR_MAX)
CX_CHECKED(signed char, c_schar, CHAR_BIT, SCHAR_MIN, SCHAR_MAX)
CX_CHECKED(unsigned char, c_uchar, CHAR_BIT, 0, UCHAR_MAX)
CX_CHECKED(short, c_short, SHRT_WIDTH, SHRT_MIN, SHRT_MAX)
CX_CHECKED(unsigned short, c_ushort, USHRT_WIDTH, 0, USHRT_MAX)
CX_CHECKED(int, c_int, INT_WIDTH, INT_MIN, INT_MAX)
CX_CHECKED(unsigned, c_uint, UINT_WIDTH, 0, UINT_MAX)
CX_CHECKED(long, c_long, LONG_WIDTH, LONG_MIN, LONG_MAX)
CX_CHECKED(unsigned long, c_ulong, ULONG_WIDTH, 0, ULONG_MAX)
CX_CHECKED(long long, c_longlong, LLONG_WIDTH, LLONG_MIN, LLONG_MAX)
CX_CHECKED(unsigned long long, c_ulonglong, ULLONG_WIDTH, 0, ULLONG_MAX)

// An index, checked against the length it must stay under
static inline size_t cx_check_index(size_t const index, size_t const length, char const* const where)
{
    if (index >= length)
    {
        cx_fail(where, "index out of bounds");
    }
    return index;
}

// A slice's ends, checked: start <= end <= length
static inline void cx_check_slice(size_t const start, size_t const end, size_t const length, char const* const where)
{
    if (start > end || end > length)
    {
        cx_fail(where, "slice out of bounds");
    }
}

// An owner written into a place that may still own: it must be empty (a bug otherwise, as an index out of bounds)
static inline void cx_check_empty(bool const empty, char const* const where)
{
    if (!empty)
    {
        cx_fail(where, "this place still owns memory");
    }
}

// equal(a, b): the same length and the same items (integers, bools, pointers or plain enums: no padding, no
// floats, so their bytes say it)
static inline bool cx_equal(void const* const a, size_t const a_length, void const* const b, size_t const b_length, size_t const size)
{
    return a_length == b_length && (a_length == 0 || memcmp(a, b, a_length * size) == 0);
}

// Memory: owners are malloc'd. Built with -DCX_COUNT_ALLOCATIONS, the program counts its live allocations and,
// at exit, fails if any is left (the tests prove everything is freed). The cx_try_ forms give NULL when out of
// memory; the others stop the program.
#ifdef CX_COUNT_ALLOCATIONS
// One count for the program: in a program of several files, the root's (the others define CX_MODULE)
#ifdef CX_MODULE
extern size_t cx_live_allocations;
#else
size_t cx_live_allocations = 0;
#endif

static void cx_report_allocations(void)
{
    if (cx_live_allocations != 0)
    {
        fflush(stdout);
        fprintf(stderr, "cx: %zu allocation%s never freed\n", cx_live_allocations, cx_live_allocations == 1 ? "" : "s");
        fflush(stderr);
        _Exit(1);
    }
}

static inline void cx_counted(int const change)
{
    static bool registered = false;
    if (!registered)
    {
        atexit(cx_report_allocations);
        registered = true;
    }
    cx_live_allocations = change > 0 ? cx_live_allocations + 1 : cx_live_allocations - 1;
}
#else
static inline void cx_counted(int const change)
{
    (void)change;
}
#endif

// adopt(p): memory C allocated becomes an owner, counted like Cx's own; leak(p): an owner given up for good
static inline void* cx_adopt(void const* const memory)
{
    if (memory != NULL)
    {
        cx_counted(1);
    }
    return (void*)memory;
}

static inline void* cx_leak(void* const memory)
{
    if (memory != NULL)
    {
        cx_counted(-1);
    }
    return memory;
}

static inline void* cx_try_allocate(size_t const size)
{
    void* const memory = malloc(size == 0 ? 1 : size);
    if (memory != NULL)
    {
        cx_counted(1);
    }
    return memory;
}

static inline void* cx_allocate(size_t const size, char const* const where)
{
    void* const memory = cx_try_allocate(size);
    if (memory == NULL)
    {
        cx_fail(where, "out of memory");
    }
    return memory;
}

// count items of size bytes, all zeros (calloc catches count * size overflowing)
static inline void* cx_try_allocate_items(size_t const count, size_t const size)
{
    void* const memory = calloc(count == 0 ? 1 : count, size);
    if (memory != NULL)
    {
        cx_counted(1);
    }
    return memory;
}

static inline void* cx_allocate_items(size_t const count, size_t const size, char const* const where)
{
    void* const memory = cx_try_allocate_items(count, size);
    if (memory == NULL)
    {
        cx_fail(where, "out of memory");
    }
    return memory;
}

static inline void cx_free(void* const memory)
{
    if (memory != NULL)
    {
        cx_counted(-1);
        free(memory);
    }
}

// From old_count items to count, the new ones zeros; out of memory, NULL, and the old items stay (still owned)
static inline void* cx_try_resize(void* const items, size_t const old_count, size_t const count, size_t const size)
{
    size_t bytes = 0;
    if (__builtin_mul_overflow(count == 0 ? 1 : count, size, &bytes))
    {
        return NULL; // the old items stay where they are, still owned
    }
    unsigned char* const memory = realloc(items, bytes);
    if (memory == NULL)
    {
        return NULL;
    }
    if (items == NULL)
    {
        cx_counted(1); // from no buffer ([]): a new allocation
    }
    if (count > old_count)
    {
        memset(memory + old_count * size, 0, (count - old_count) * size);
    }
    return memory;
}

static inline void* cx_resize(void* const items, size_t const old_count, size_t const count, size_t const size, char const* const where)
{
    void* const memory = cx_try_resize(items, old_count, count, size);
    if (memory == NULL)
    {
        cx_fail(where, "out of memory");
    }
    return memory;
}

// A new allocation of the same bytes (copy)
static inline void* cx_try_duplicate(void const* const items, size_t const size)
{
    void* const memory = cx_try_allocate(size);
    if (memory != NULL && size != 0)
    {
        memcpy(memory, items, size);
    }
    return memory;
}

static inline void* cx_duplicate(void const* const items, size_t const size, char const* const where)
{
    void* const memory = cx_try_duplicate(items, size);
    if (memory == NULL)
    {
        cx_fail(where, "out of memory");
    }
    return memory;
}

#endif
