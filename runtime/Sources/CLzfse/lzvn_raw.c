// rules_applejuice (not part of Apple's LZFSE): raw LZVN through the reference decoder's lzvn_decode.
#include "lzvn_raw.h"
#include <string.h>
#include "lzvn_decode_base.h"

size_t lzvn_raw_decode(void *dst, size_t dst_size, const void *src, size_t src_size) {
  lzvn_decoder_state state;
  memset(&state, 0, sizeof(state));
  state.src = (const unsigned char *)src;
  state.src_end = state.src + src_size;
  state.dst = state.dst_begin = (unsigned char *)dst;
  state.dst_end = state.dst_begin + dst_size;
  lzvn_decode(&state);
  return (size_t)(state.dst - state.dst_begin);
}
