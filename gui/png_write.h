/* CareOS gui/png_write.h -- a picture as a PNG file, which every website takes.
 * 24-bit, no transparency. Pure: tests/host/test_png_write.c. */
#ifndef CAREOS_PNG_WRITE_H
#define CAREOS_PNG_WRITE_H
#include "pure.h"
u8 *png_write(const u32 *px, u32 w, u32 h, u32 *size);     /* 0x??RRGGBB; to kfree, NULL: no memory */
#endif
