/* CareOS gui/weburl.h -- what a person typed, or a file of theirs, as an address
 * a web browser is started with. Pure, host-tested. */
#ifndef CAREOS_WEBURL_H
#define CAREOS_WEBURL_H
#ifdef HOST_TEST
#include <stdint.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint32_t u32;
#else
#include "kernel.h"
#endif
/* An address stays one, "careos.org/x" stays as typed (the browser tries https
 * first), anything else is searched for. Never starts with '-'. false: empty or
 * too long. */
bool weburl_from_text(const char *in, char *out, u32 cap);
bool weburl_from_path(const char *path, char *out, u32 cap);   /* a CareOS file as Linux programs see it */
#endif
