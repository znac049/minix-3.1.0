/* klibc68030.c - the few C library functions the kernel uses, for the
 * SBC3 build. On the PC the kernel is linked with the full C library; this
 * keeps the 68030 kernel free of it (and of errno, stdio and the like).
 */

#include "kernel.h"
#include <signal.h>
#include <string.h>
#include <stdlib.h>

#if (CHIP == M68000)

PUBLIC int atoi(const char *s)
{
  int n = 0, neg = 0;

  if (s == NULL) return 0;
  while (*s == ' ' || *s == '\t') s++;
  if (*s == '-' || *s == '+') neg = (*s++ == '-');
  while (*s >= '0' && *s <= '9') n = n * 10 + (*s++ - '0');
  return neg ? -n : n;
}

PUBLIC void *memcpy(void *dst, const void *src, size_t n)
{
  phys_copy((phys_bytes) src, (phys_bytes) dst, (phys_bytes) n);
  return dst;
}

PUBLIC int strcmp(const char *a, const char *b)
{
  if (a == NULL || b == NULL) return a == b ? 0 : (a == NULL ? -1 : 1);
  while (*a && *a == *b) a++, b++;
  return (unsigned char) *a - (unsigned char) *b;
}

PUBLIC char *strncpy(char *dst, const char *src, size_t n)
{
  char *d = dst;

  while (n > 0 && *src) *d++ = *src++, n--;
  while (n > 0) *d++ = 0, n--;
  return dst;
}

/* Signal sets: the kernel only uses valid signal numbers */
PUBLIC int sigemptyset(sigset_t *set)
{
  *set = 0;
  return 0;
}

PUBLIC int sigaddset(sigset_t *set, int signo)
{
  *set |= (sigset_t) 1 << signo;
  return 0;
}

PUBLIC int sigdelset(sigset_t *set, int signo)
{
  *set &= ~((sigset_t) 1 << signo);
  return 0;
}

PUBLIC int sigismember(const sigset_t *set, int signo)
{
  return (*set & ((sigset_t) 1 << signo)) != 0;
}

#endif /* (CHIP == M68000) */
