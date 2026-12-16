/* The SBC3 screen's font: MegaMono 8 x 16, characters $20-$FF (ISO 8859-1),
 * each 16 rows of one byte, the leftmost pixel in the top bit (sbc3font.c).
 */
#define SBC3_FONT_FIRST		0x20
#define SBC3_FONT_LAST		0xFF
#define SBC3_FONT_HEIGHT	16

extern const u8_t sbc3_font[];
