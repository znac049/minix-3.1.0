/* $Header: /cvsup/minix/src/lib/stdio/ecvt.c,v 1.1.1.1 2005/04/21 14:56:35 beng Exp $ */

#ifndef NOFLOAT

#include	"../ansi/ext_fmt.h"
#include	"loc_incl.h"	/* SBC3: for LDOUBLE */
void _dbl_ext_cvt(double value, struct EXTEND *e);
char *_ext_str_cvt(struct EXTEND *e, int ndigit, int *decpt, int * sign, int ecvtflag);

static char *
cvt(LDOUBLE value, int ndigit, int *decpt, int *sign, int ecvtflag)
{
	struct EXTEND e;

	_dbl_ext_cvt(value, &e);
	return _ext_str_cvt(&e, ndigit, decpt, sign, ecvtflag);
}

char *
_ecvt(LDOUBLE value, int ndigit, int *decpt, int *sign)
{

	return cvt(value, ndigit, decpt, sign, 1);
}

char *
_fcvt(LDOUBLE value, int ndigit, int *decpt, int *sign)
{
	return cvt(value, ndigit, decpt, sign, 0);
}

#endif	/* NOFLOAT */
