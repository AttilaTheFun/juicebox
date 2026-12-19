// sumorder set 2: the Sobel sum's features one at a time (selects, doubled terms, shared terms, definition order)
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
#define SEL bool x0 = flags & 1, x1 = flags & 2, y0 = flags & 4, y1 = flags & 8;
// no selects, no doubling
kernel void plain(IN) { half TL = V(0), BL = V(1), TR = V(2), BR = V(3), R = V(4), L = V(5);
    o[i] = half2(((R + TR) + BR) - (BL + (L + TL)), 0.0h); }
// doubling, no selects
kernel void dbl(IN) { half TL = V(0), BL = V(1), TR = V(2), BR = V(3), R2 = V(4) * 2.0h, L2 = V(5) * 2.0h;
    o[i] = half2(((R2 + TR) + BR) - (BL + (L2 + TL)), 0.0h); }
// selects, no doubling
kernel void sel(IN) { SEL half TL = (x0 && y0) ? V(0) : 0.0h, BL = (x0 && y1) ? V(1) : 0.0h, TR = (x1 && y0) ? V(2) : 0.0h, BR = (x1 && y1) ? V(3) : 0.0h;
    half R = x1 ? V(4) : 0.0h, L = x0 ? V(5) : 0.0h;
    o[i] = half2(((R + TR) + BR) - (BL + (L + TL)), 0.0h); }
// selects on single flags only
kernel void sel1(IN) { SEL half TL = x0 ? V(0) : 0.0h, BL = x0 ? V(1) : 0.0h, TR = x1 ? V(2) : 0.0h, BR = x1 ? V(3) : 0.0h;
    half R2 = x1 ? V(4) * 2.0h : 0.0h, L2 = x0 ? V(5) * 2.0h : 0.0h;
    o[i] = half2(((R2 + TR) + BR) - (BL + (L2 + TL)), 0.0h); }
// the full x sum, its leaves defined in the opposite order
kernel void rev(IN) { SEL half L2 = x0 ? V(5) * 2.0h : 0.0h, R2 = x1 ? V(4) * 2.0h : 0.0h;
    half BR = (x1 && y1) ? V(3) : 0.0h, TR = (x1 && y0) ? V(2) : 0.0h, BL = (x0 && y1) ? V(1) : 0.0h, TL = (x0 && y0) ? V(0) : 0.0h;
    o[i] = half2(((R2 + TR) + BR) - (BL + (L2 + TL)), 0.0h); }
// both sums, as sobel in set 1, but the corners loaded twice (not shared)
kernel void unshared(IN) { SEL
    half TL = (x0 && y0) ? V(0) : 0.0h, BL = (x0 && y1) ? V(1) : 0.0h, TR = (x1 && y0) ? V(2) : 0.0h, BR = (x1 && y1) ? V(3) : 0.0h;
    half TLb = (x0 && y0) ? V(0) : 0.0h, BLb = (x0 && y1) ? V(1) : 0.0h, TRb = (x1 && y0) ? V(2) : 0.0h, BRb = (x1 && y1) ? V(3) : 0.0h;
    half R2 = x1 ? V(4) * 2.0h : 0.0h, L2 = x0 ? V(5) * 2.0h : 0.0h, D2 = y1 ? V(6) * 2.0h : 0.0h, U2 = y0 ? V(7) * 2.0h : 0.0h;
    o[i] = half2(((R2 + TR) + BR) - (BL + (L2 + TL)), ((D2 + BLb) + BRb) - (TRb + (U2 + TLb))); }
