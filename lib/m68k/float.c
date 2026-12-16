/* float.c - frexp() and modf() for the SBC3's 68030 (no FPU: doubles are
 * IEEE 754, handled by gcc's software floating point). On the PC these are
 * in assembler (lib/i386/misc); here they work on the bits of the double:
 * sign 1, exponent 11 (biased by 1023), fraction 52, big-endian.
 */

#include <math.h>

typedef union {
  double d;
  struct { unsigned long hi, lo; } w;
} bits_t;

#define EXP_SHIFT	20			/* in the high word */
#define EXP_MASK	0x7FF00000UL
#define EXP_BIAS	1023
#define FRAC_HI_MASK	0x000FFFFFUL

double frexp(double value, int *eptr)
{
/* value = fraction * 2^*eptr, with 0.5 <= |fraction| < 1 (or 0). */
  bits_t b;
  int e;

  b.d = value;
  e = (b.w.hi & EXP_MASK) >> EXP_SHIFT;

  if (e == 0) {
	if ((b.w.hi & FRAC_HI_MASK) == 0 && b.w.lo == 0) {	/* zero */
		*eptr = 0;
		return value;
	}
	/* Denormal: scale it up into the normal range first. */
	b.d *= 18014398509481984.0;		/* 2^54 */
	e = (b.w.hi & EXP_MASK) >> EXP_SHIFT;
	*eptr = e - (EXP_BIAS - 1) - 54;
  } else if (e == 0x7FF) {			/* infinity or NaN */
	*eptr = 0;
	return value;
  } else {
	*eptr = e - (EXP_BIAS - 1);
  }

  /* An exponent of -1: 0.5 <= |fraction| < 1 */
  b.w.hi = (b.w.hi & ~EXP_MASK) | ((unsigned long) (EXP_BIAS - 1) << EXP_SHIFT);
  return b.d;
}

double modf(double value, double *iptr)
{
/* Split value into its integer part (*iptr) and its fraction (returned),
 * both with value's sign.
 */
  bits_t b;
  int e;
  unsigned long mask_hi, mask_lo;

  b.d = value;
  e = (int) ((b.w.hi & EXP_MASK) >> EXP_SHIFT) - EXP_BIAS;

  if (e < 0) {				/* |value| < 1: all fraction */
	b.w.hi &= 0x80000000UL;		/* +-0 */
	b.w.lo = 0;
	*iptr = b.d;
	return value;
  }
  if (e >= 52) {			/* no fraction bits (or inf, NaN) */
	*iptr = value;
	if (e == 0x7FF - EXP_BIAS &&
		((b.w.hi & FRAC_HI_MASK) != 0 || b.w.lo != 0)) return value;
	b.w.hi &= 0x80000000UL;		/* +-0 */
	b.w.lo = 0;
	return b.d;
  }

  /* Clear the fraction bits below the binary point for the integer part. */
  if (e < 20) {
	mask_hi = FRAC_HI_MASK >> e;
	mask_lo = 0xFFFFFFFFUL;
  } else {
	mask_hi = 0;
	mask_lo = 0xFFFFFFFFUL >> (e - 20);
  }
  b.w.hi &= ~mask_hi;
  b.w.lo &= ~mask_lo;
  *iptr = b.d;
  return value - b.d;
}
