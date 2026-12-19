// sumorder set 4: the Sobel sums with RenderBox's kind of bounds (built with SUMORDER_PRE=mem2reg,simplifycfg): each
// side's in-bounds flags as a bool2, a corner in bounds when both its sides are (all(), or && of two lanes)
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
#define LOADS half a0 = V(0), a1 = V(1), a2 = V(2), a3 = V(3), a4 = V(4), a5 = V(5), a6 = V(6), a7 = V(7);
#define BOUNDS bool2 lo = bool2((flags & 1) != 0, (flags & 4) != 0), hi = bool2((flags & 2) != 0, (flags & 8) != 0);
// as RenderBox: corners TL all(lo), BR all(hi), TR hi.x && lo.y, BL lo.x && hi.y; sides by one lane
#define TERMS half TL = select(0.0h, a0, all(lo)), BL = select(0.0h, a1, lo.x && hi.y), TR = select(0.0h, a2, hi.x && lo.y), \
    BR = select(0.0h, a3, all(hi)), R2 = select(0.0h, a4 * 2.0h, hi.x), L2 = select(0.0h, a5 * 2.0h, lo.x), \
    D2 = select(0.0h, a6 * 2.0h, hi.y), U2 = select(0.0h, a7 * 2.0h, lo.y);
kernel void rbv(IN) { LOADS BOUNDS TERMS
    o[i] = half2(((R2 + TR) + BR) - (BL + (L2 + TL)), ((D2 + BL) + BR) - (TR + (U2 + TL))); }
kernel void rbv_x(IN) { LOADS BOUNDS TERMS
    o[i] = half2(((R2 + TR) + BR) - (BL + (L2 + TL)), 0.0h); }
kernel void rbv_y(IN) { LOADS BOUNDS TERMS
    o[i] = half2(0.0h, ((D2 + BL) + BR) - (TR + (U2 + TL))); }
// the corners by && of two lanes everywhere (no all())
kernel void rba(IN) { LOADS BOUNDS
    half TL = select(0.0h, a0, lo.x && lo.y), BL = select(0.0h, a1, lo.x && hi.y), TR = select(0.0h, a2, hi.x && lo.y), BR = select(0.0h, a3, hi.x && hi.y);
    half R2 = select(0.0h, a4 * 2.0h, hi.x), L2 = select(0.0h, a5 * 2.0h, lo.x), D2 = select(0.0h, a6 * 2.0h, hi.y), U2 = select(0.0h, a7 * 2.0h, lo.y);
    o[i] = half2(((R2 + TR) + BR) - (BL + (L2 + TL)), ((D2 + BL) + BR) - (TR + (U2 + TL))); }
