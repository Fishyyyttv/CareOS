/* gui/scale.h -- smooth scaled copy between 32-bit pixel buffers (pure, SSE2). */
#ifndef CAREOS_SCALE_H
#define CAREOS_SCALE_H
#include "pure.h"
#include "blit.h"

#define SCALE_MAX_W 8192

/* Fill box b of dst (dst_stride pixels per row) from src with bilinear
 * filtering. Destination pixel (x, y) samples the source at
 * (u0 + x*du, v0 + y*dv) in Q16 source pixels, where a whole number is a pixel
 * centre; positions off the source repeat its edge. du = dv = 65536 with whole
 * offsets is an exact copy. Strides are in pixels. All four channels are
 * filtered alike. The caller guarantees b lies inside dst.
 * False, with nothing written, when a size is empty, du is 0 or sw > SCALE_MAX_W.
 * Task context, or a band of par_rows: XMM registers and a row buffer per processor. */
bool scale_bilinear(u32 *dst, u32 dst_stride, blit_box_t b, const u32 *src, i32 sw, i32 sh,
                    u32 src_stride, i64 u0, i64 v0, u32 du, u32 dv);

/* The same, but each pixel is the mean of four filtered samples inside it: for
 * a picture that stands still. At most SCALE_MAX_W / 2 pixels wide. */
bool scale_smooth(u32 *dst, u32 dst_stride, blit_box_t b, const u32 *src, i32 sw, i32 sh,
                  u32 src_stride, i64 u0, i64 v0, u32 du, u32 dv);

#endif
