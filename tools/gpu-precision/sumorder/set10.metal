// sumorder set 10: set 5's RenderBox layout with per-thread bounds (built with SUMORDER_PRE=mem2reg,simplifycfg): the
// position from the thread's index (always in bounds), so the selects' conditions differ from thread to thread as a
// fragment's do. Corners by all()/&& (rbt) or & (rbt_and); x sum alone (rbt_x).
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
#define HEAD \
    float2 p = float2(float(i % 128u) + 10.0f, float(i / 128u) + 10.0f); \
    float2 lo = p - 1.0f, hi = p + 1.0f; \
    half L = V(5), R = V(4), U = V(7), D = V(6), TLv = V(0), TRv = V(2), BLv = V(1), BRv = V(3); \
    bool2 inlo = (lo >= float2(0.0f)) && (lo <= float2(100000.0f)), inhi = (hi >= float2(0.0f)) && (hi <= float2(100000.0f));
#define SIDES half R2 = select(0.0h, R * 2.0h, inhi.x), L2 = select(0.0h, L * 2.0h, inlo.x), D2 = select(0.0h, D * 2.0h, inhi.y), U2 = select(0.0h, U * 2.0h, inlo.y);
#define SUMS half gx = ((R2 + TR) + BR) - (BL + (L2 + TL)); half gy = ((D2 + BL) + BR) - (TR + (U2 + TL));
kernel void rbt(IN) { HEAD
    half TL = select(0.0h, TLv, all(inlo)), BL = select(0.0h, BLv, inlo.x && inhi.y), TR = select(0.0h, TRv, inhi.x && inlo.y), BR = select(0.0h, BRv, all(inhi));
    SIDES SUMS o[i] = half2(gx, gy); }
kernel void rbt_and(IN) { HEAD
    half TL = select(0.0h, TLv, inlo.x & inlo.y), BL = select(0.0h, BLv, inlo.x & inhi.y), TR = select(0.0h, TRv, inhi.x & inlo.y), BR = select(0.0h, BRv, inhi.x & inhi.y);
    SIDES SUMS o[i] = half2(gx, gy); }
kernel void rbt_x(IN) { HEAD
    half TL = select(0.0h, TLv, all(inlo)), BL = select(0.0h, BLv, inlo.x && inhi.y), TR = select(0.0h, TRv, inhi.x && inlo.y), BR = select(0.0h, BRv, all(inhi));
    SIDES SUMS o[i] = half2(gx, 0.0h); }
