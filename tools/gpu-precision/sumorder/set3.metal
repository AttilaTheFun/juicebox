// sumorder set 3: the Sobel x sum over selected terms, straight-line (every load done, then select(), as RenderBox's
// samples): which selected terms the back end keeps together
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
#define LOADS half a0 = V(0), a1 = V(1), a2 = V(2), a3 = V(3), a4 = V(4), a5 = V(5);
#define CONDS bool x0 = (flags & 1) != 0, x1 = (flags & 2) != 0, y0 = (flags & 4) != 0, y1 = (flags & 8) != 0;
#define GX(R2, TR, BR, L2, TL, BL) (((R2 + TR) + BR) - (BL + (L2 + TL)))
// RenderBox's conditions: sides on one bound, corners on two
kernel void rb(IN) { LOADS CONDS
    half TL = select(0.0h, a0, x0 && y0), BL = select(0.0h, a1, x0 && y1), TR = select(0.0h, a2, x1 && y0), BR = select(0.0h, a3, x1 && y1);
    half R2 = select(0.0h, a4 * 2.0h, x1), L2 = select(0.0h, a5 * 2.0h, x0);
    o[i] = half2(GX(R2, TR, BR, L2, TL, BL), 0.0h); }
// every term on one condition per side
kernel void side(IN) { LOADS CONDS
    half TL = select(0.0h, a0, x0), BL = select(0.0h, a1, x0), TR = select(0.0h, a2, x1), BR = select(0.0h, a3, x1);
    half R2 = select(0.0h, a4 * 2.0h, x1), L2 = select(0.0h, a5 * 2.0h, x0);
    o[i] = half2(GX(R2, TR, BR, L2, TL, BL), 0.0h); }
// every term on its own condition
kernel void own(IN) { LOADS bool c0 = (flags & 1) != 0, c1 = (flags & 2) != 0, c2 = (flags & 4) != 0, c3 = (flags & 8) != 0, c4 = (flags & 3) != 0, c5 = (flags & 5) != 0;
    half TL = select(0.0h, a0, c0), BL = select(0.0h, a1, c1), TR = select(0.0h, a2, c2), BR = select(0.0h, a3, c3);
    half R2 = select(0.0h, a4 * 2.0h, c4), L2 = select(0.0h, a5 * 2.0h, c5);
    o[i] = half2(GX(R2, TR, BR, L2, TL, BL), 0.0h); }
// all on one condition
kernel void one(IN) { LOADS CONDS
    half TL = select(0.0h, a0, x0), BL = select(0.0h, a1, x0), TR = select(0.0h, a2, x0), BR = select(0.0h, a3, x0);
    half R2 = select(0.0h, a4 * 2.0h, x0), L2 = select(0.0h, a5 * 2.0h, x0);
    o[i] = half2(GX(R2, TR, BR, L2, TL, BL), 0.0h); }
// no doubling, RenderBox's conditions
kernel void rb_nodbl(IN) { LOADS CONDS
    half TL = select(0.0h, a0, x0 && y0), BL = select(0.0h, a1, x0 && y1), TR = select(0.0h, a2, x1 && y0), BR = select(0.0h, a3, x1 && y1);
    half R2 = select(0.0h, a4, x1), L2 = select(0.0h, a5, x0);
    o[i] = half2(GX(R2, TR, BR, L2, TL, BL), 0.0h); }
