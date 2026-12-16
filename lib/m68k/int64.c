/* int64.c - 64-bit arithmetic on u64_t for the 68000 family, in C with
 * gcc's long long: the counterpart of lib/i386/int64/*.s. u64_t is a
 * pair of 32-bit words, _[0] the low and _[1] the high, as on the PC.
 */
#include <minix/u64.h>
#include <limits.h>

typedef unsigned long long ull;

static ull v(u64_t i) { return ((ull) i._[1] << 32) | i._[0]; }
static u64_t mk(ull x) { u64_t r; r._[0] = (u32_t) x; r._[1] = (u32_t) (x >> 32); return r; }

u64_t add64(u64_t i, u64_t j)		{ return mk(v(i) + v(j)); }
u64_t add64u(u64_t i, unsigned j)	{ return mk(v(i) + j); }
u64_t add64ul(u64_t i, unsigned long j)	{ return mk(v(i) + j); }
u64_t sub64(u64_t i, u64_t j)		{ return mk(v(i) - v(j)); }
u64_t sub64u(u64_t i, unsigned j)	{ return mk(v(i) - j); }
u64_t sub64ul(u64_t i, unsigned long j)	{ return mk(v(i) - j); }
unsigned diff64(u64_t i, u64_t j)	{ return (unsigned) (v(i) - v(j)); }
u64_t cvu64(unsigned i)			{ return mk(i); }
u64_t cvul64(unsigned long i)		{ return mk(i); }
unsigned long div64u(u64_t i, unsigned j) { return (unsigned long) (v(i) / j); }
unsigned rem64u(u64_t i, unsigned j)	{ return (unsigned) (v(i) % j); }
u64_t mul64u(unsigned long i, unsigned j) { return mk((ull) i * j); }
unsigned long ex64lo(u64_t i)		{ return i._[0]; }
unsigned long ex64hi(u64_t i)		{ return i._[1]; }
u64_t make64(unsigned long lo, unsigned long hi) { return mk(((ull) hi << 32) | lo); }

/* Conversions down to 32 bits saturate, as on the PC */
unsigned cv64u(u64_t i)		{ return i._[1] ? UINT_MAX : i._[0]; }
unsigned long cv64ul(u64_t i)	{ return i._[1] ? ULONG_MAX : i._[0]; }

int cmp64(u64_t i, u64_t j)	{ return v(i) < v(j) ? -1 : v(i) > v(j); }
int cmp64u(u64_t i, unsigned j)	{ return v(i) < j ? -1 : v(i) > j; }
int cmp64ul(u64_t i, unsigned long j) { return v(i) < j ? -1 : v(i) > j; }
