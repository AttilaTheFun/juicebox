// rules_applejuice (not part of Apple's LZFSE): raw LZVN, as APFS's decmpfs stores it (no LZFSE block header).
#ifndef LZVN_RAW_H
#define LZVN_RAW_H
#include <stddef.h>
// Decodes `src` into `dst`, stopping at LZVN's end-of-stream or when `dst` is full; returns the bytes written.
size_t lzvn_raw_decode(void *dst, size_t dst_size, const void *src, size_t src_size);
#endif
