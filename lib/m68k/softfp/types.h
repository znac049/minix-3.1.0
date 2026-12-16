/* The integer types softfp.c and arith.c use (they come from the board's
 * library, whose <ctype.h> has them). Minix's <stdint.h> won't do: its
 * 64-bit types are structs. Included first, with gcc's -include.
 */
typedef signed char int8_t;
typedef unsigned char uint8_t;
typedef short int16_t;
typedef unsigned short uint16_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef long long int64_t;
typedef unsigned long long uint64_t;
