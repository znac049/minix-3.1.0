/*
MIT License

Copyright (c) 2026 Bob Green

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

/*
 * SBC3 Minix: from the board's library (mega-micros-sbc3, src/lib/vbcc/
 * vbccrt.c, commit e87d4fe), with only its math.h constants taken out.
 */

/*
 * The run-time support code from vbcc calls: 64-bit integer arithmetic,
 * and floating point without an FPU. vbcc's own library has these in
 * assembler; here gcc compiles them, using its own 64-bit code and
 * softfp, so both compilers' programs work the same way.
 *
 * Every argument is on the stack and the result comes back in d0 (d0/d1
 * for 64 bits), as for a C function: vbcc does this unless it's given
 * -amiga-softfloat or -vbcccall. The names are as vbcc emits them with
 * -elf; the 64-bit ones have the CPU in their names, so there's one for
 * each of the 68000, 68020/30/40 and 68060.
 */

#include <stdint.h>

typedef long long sll;
typedef unsigned long long ull;

/* (Minix: the board's library's constants for its math.h aren't needed:
 * Minix's HUGE_VAL is a function, __huge_val().)
 */

/* 64-bit integer arithmetic */

#define BINARY64(name, type, op) \
    type name(type a, type b); \
    type name(type a, type b) { return a op b; }

#define ALL_CPUS(base, type, op) \
    BINARY64(base, type, op) \
    BINARY64(base##_020, type, op) \
    BINARY64(base##_060, type, op)

ALL_CPUS(__mulint64, sll, *)
ALL_CPUS(__divsint64, sll, /)
ALL_CPUS(__divuint64, ull, /)
ALL_CPUS(__modsint64, sll, %)
ALL_CPUS(__moduint64, ull, %)

// Shifts: vbcc calls these by both names
#define SHIFTS(lsh, rshs, rshu) \
    sll lsh(sll a, int n); \
    sll rshs(sll a, int n); \
    ull rshu(ull a, int n); \
    sll lsh(sll a, int n) { return (sll)((ull)a << n); } \
    sll rshs(sll a, int n) { return a >> n; } \
    ull rshu(ull a, int n) { return a >> n; }

SHIFTS(__lshint64, __rshsint64, __rshuint64)
SHIFTS(_lshint64, _rshsint64, _rshuint64)

/* Floating point: float ("l"), double ("d") */

#define FN1(name, rtype, atype, expr) \
    rtype name(atype a); \
    rtype name(atype a) { return expr; }

#define FN2(name, type, op) \
    type name(type a, type b); \
    type name(type a, type b) { return a op b; }

FN2(_ieeeaddl, float, +)
FN2(_ieeesubl, float, -)
FN2(_ieeemull, float, *)
FN2(_ieeedivl, float, /)
FN2(_ieeeaddd, double, +)
FN2(_ieeesubd, double, -)
FN2(_ieeemuld, double, *)
FN2(_ieeedivd, double, /)

FN1(_ieeenegl, float, float, -a)
FN1(_ieeenegd, double, double, -a)

// Between float and double
FN1(_ieees2d, double, float, (double)a)
FN1(_ieeed2s, float, double, (float)a)

// From integers
FN1(_ieeefltsl, float, long, (float)a)
FN1(_ieeefltsd, double, long, (double)a)
FN1(_ieeefltul, float, unsigned long, (float)a)
FN1(_ieeefltud, double, unsigned long, (double)a)
FN1(_sint64toflt32, float, sll, (float)a)
FN1(_sint64toflt64, double, sll, (double)a)
FN1(_uint64toflt32, float, ull, (float)a)
FN1(_uint64toflt64, double, ull, (double)a)

/*
 * To integers (towards zero, as C does). vbcc calls the signed ones for
 * unsigned results too (unsigned long x = d uses _ieeefixdsl), so they
 * convert through 64 bits and keep the low bits: then a value too big
 * for the signed type, but not the unsigned one, still comes out right.
 */
FN1(_ieeefixlsl, long, float, (long)(sll)a)
FN1(_ieeefixlsw, short, float, (short)(sll)a)
FN1(_ieeefixlsb, signed char, float, (signed char)(sll)a)
FN1(_ieeefixdsl, long, double, (long)(sll)a)
FN1(_ieeefixdsw, short, double, (short)(sll)a)
FN1(_ieeefixdsb, signed char, double, (signed char)(sll)a)
FN1(_ieeefixlul, unsigned long, float, (unsigned long)a)
FN1(_ieeefixluw, unsigned short, float, (unsigned short)a)
FN1(_ieeefixlub, unsigned char, float, (unsigned char)a)
FN1(_ieeefixdul, unsigned long, double, (unsigned long)a)
FN1(_ieeefixduw, unsigned short, double, (unsigned short)a)
FN1(_ieeefixdub, unsigned char, double, (unsigned char)a)
FN1(_flt32tosint64, sll, float, (sll)a)
FN1(_flt64tosint64, sll, double, (sll)a)
FN1(_flt32touint64, ull, float, (ull)a)
FN1(_flt64touint64, ull, double, (ull)a)

/*
 * Comparisons: negative, zero or positive, as a is less than, equal to or
 * greater than b; vbcc then tests the result. With a NaN there's no right
 * answer for every test: 1 makes <, <= and == false and != true, but >
 * and >= true.
 */
int _ieeecmpl(float a, float b);
int _ieeecmpd(double a, double b);
int _ieeetstl(float a);
int _ieeetstd(double a);

int _ieeecmpl(float a, float b) { return (a < b) ? -1 : (a == b) ? 0 : 1; }
int _ieeecmpd(double a, double b) { return (a < b) ? -1 : (a == b) ? 0 : 1; }
int _ieeetstl(float a) { return (a < 0) ? -1 : (a == 0) ? 0 : 1; }
int _ieeetstd(double a) { return (a < 0) ? -1 : (a == 0) ? 0 : 1; }
