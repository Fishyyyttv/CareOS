/* CareOS include/pageref.h -- reference counts for physical frames shared
 * between address spaces (Linux fork copy-on-write). A frame Linux code maps
 * is registered with page_ref_get (count 1); fork adds owners; whoever drops
 * the last owner frees the frame. Frames nobody registered keep count 0 and
 * are never freed from here. */
#ifndef CAREOS_PAGEREF_H
#define CAREOS_PAGEREF_H
#include <stdint.h>
#include <stdbool.h>

#define PAGEREF_FRAMES (1u << 20)      /* frames below 4 GiB */

bool     page_ref_init(void);          /* false when the table cannot be allocated */
void     page_ref_get(uint32_t frame);
uint32_t page_ref_put(uint32_t frame); /* remaining owners; frees the frame at 0 */
uint32_t page_ref_count(uint32_t frame);
#endif
