// sumorder set 5: the Sobel sums laid out as RenderBox's distance seed's AIR has them (built with
// SUMORDER_PRE=mem2reg,simplifycfg): bounds from float compares of a position (always in bounds here), the neighbours
// loaded in its order (left, right, up, down, then the corners), selects made in its order, then the two sums
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
#define BODY \
    float2 p = float2(float(flags), float(flags)); \
    float2 lo = p - 1.0f, hi = p + 1.0f; \
    half L = V(5), R = V(4), U = V(7), D = V(6), TLv = V(0), TRv = V(2), BLv = V(1), BRv = V(3); \
    bool2 inlo = (lo >= float2(0.0f)) && (lo <= float2(100.0f)), inhi = (hi >= float2(0.0f)) && (hi <= float2(100.0f)); \
    half TL = select(0.0h, TLv, all(inlo)); \
    half BL = select(0.0h, BLv, inlo.x && inhi.y); \
    half TR = select(0.0h, TRv, inhi.x && inlo.y); \
    half BR = select(0.0h, BRv, all(inhi)); \
    half R2 = select(0.0h, R * 2.0h, inhi.x), L2 = select(0.0h, L * 2.0h, inlo.x), D2 = select(0.0h, D * 2.0h, inhi.y), U2 = select(0.0h, U * 2.0h, inlo.y); \
    half gx = ((R2 + TR) + BR) - (BL + (L2 + TL)); \
    half gy = ((D2 + BL) + BR) - (TR + (U2 + TL));
kernel void rbf(IN) { BODY o[i] = half2(gx, gy); }
kernel void rbf_x(IN) { BODY o[i] = half2(gx, 0.0h); }
