// sumorder set 6: set 5's reproduction of RenderBox's order, one feature changed at a time
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
#define POS float2 p = float2(float(flags), float(flags)); float2 lo = p - 1.0f, hi = p + 1.0f;
#define LOADS_RB half L = V(5), R = V(4), U = V(7), D = V(6), TLv = V(0), TRv = V(2), BLv = V(1), BRv = V(3);
#define LOADS_IDX half TLv = V(0), BLv = V(1), TRv = V(2), BRv = V(3), R = V(4), L = V(5), D = V(6), U = V(7);
#define INB bool2 inlo = (lo >= float2(0.0f)) && (lo <= float2(100.0f)), inhi = (hi >= float2(0.0f)) && (hi <= float2(100.0f));
#define CORNERS half TL = select(0.0h, TLv, all(inlo)), BL = select(0.0h, BLv, inlo.x && inhi.y), TR = select(0.0h, TRv, inhi.x && inlo.y), BR = select(0.0h, BRv, all(inhi));
#define SIDES half R2 = select(0.0h, R * 2.0h, inhi.x), L2 = select(0.0h, L * 2.0h, inlo.x), D2 = select(0.0h, D * 2.0h, inhi.y), U2 = select(0.0h, U * 2.0h, inlo.y);
#define SUMS half gx = ((R2 + TR) + BR) - (BL + (L2 + TL)); half gy = ((D2 + BL) + BR) - (TR + (U2 + TL)); o[i] = half2(gx, gy);
kernel void base(IN) { POS LOADS_RB INB CORNERS SIDES SUMS }
// loads in index order
kernel void loads_idx(IN) { POS LOADS_IDX INB CORNERS SIDES SUMS }
// the side selects made before the corner selects
kernel void sides_first(IN) { POS LOADS_RB INB SIDES CORNERS SUMS }
// the corners' conditions as & of lanes (no all(), no &&)
kernel void conds_and(IN) { POS LOADS_RB INB
    half TL = select(0.0h, TLv, inlo.x & inlo.y), BL = select(0.0h, BLv, inlo.x & inhi.y), TR = select(0.0h, TRv, inhi.x & inlo.y), BR = select(0.0h, BRv, inhi.x & inhi.y);
    SIDES SUMS }
// the bounds from the flags (no float compares)
kernel void conds_flags(IN) { LOADS_RB
    bool2 inlo = bool2((flags & 1) != 0, (flags & 4) != 0), inhi = bool2((flags & 2) != 0, (flags & 8) != 0);
    CORNERS SIDES SUMS }
// the loads after the bounds
kernel void loads_late(IN) { POS INB LOADS_RB CORNERS SIDES SUMS }
