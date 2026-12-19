// sumorder set 1: sums whose order the AIR keeps (compiled at -O0, then mem2reg only), as written here
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
// a Sobel's two sums as RenderBox's distance seed writes them: shared corners, doubled sides, bounds selects
kernel void sobel(IN) {
    bool x0 = flags & 1, x1 = flags & 2, y0 = flags & 4, y1 = flags & 8;
    half TL = (x0 && y0) ? V(0) : 0.0h, BL = (x0 && y1) ? V(1) : 0.0h, TR = (x1 && y0) ? V(2) : 0.0h, BR = (x1 && y1) ? V(3) : 0.0h;
    half R2 = x1 ? V(4) * 2.0h : 0.0h, L2 = x0 ? V(5) * 2.0h : 0.0h, D2 = y1 ? V(6) * 2.0h : 0.0h, U2 = y0 ? V(7) * 2.0h : 0.0h;
    half gx = ((R2 + TR) + BR) - (BL + (L2 + TL));
    half gy = ((D2 + BL) + BR) - (TR + (U2 + TL));
    o[i] = half2(gx, gy);
}
kernel void sobel_x(IN) {
    bool x0 = flags & 1, x1 = flags & 2, y0 = flags & 4, y1 = flags & 8;
    half TL = (x0 && y0) ? V(0) : 0.0h, BL = (x0 && y1) ? V(1) : 0.0h, TR = (x1 && y0) ? V(2) : 0.0h, BR = (x1 && y1) ? V(3) : 0.0h;
    half R2 = x1 ? V(4) * 2.0h : 0.0h, L2 = x0 ? V(5) * 2.0h : 0.0h;
    o[i] = half2(((R2 + TR) + BR) - (BL + (L2 + TL)), 0.0h);
}
kernel void sub6(IN) { o[i] = half2(((V(0) + V(1)) + V(2)) - (V(5) + (V(3) + V(4))), 0.0h); }
kernel void lchain4(IN) { o[i] = half2(((V(0) + V(1)) + V(2)) + V(3), 0.0h); }
kernel void rchain4(IN) { o[i] = half2(V(0) + (V(1) + (V(2) + V(3))), 0.0h); }
kernel void pairs4(IN) { o[i] = half2((V(0) + V(1)) + (V(2) + V(3)), 0.0h); }
kernel void a_minus_bc(IN) { o[i] = half2(V(0) - (V(1) + V(2)), 0.0h); }
kernel void ab_minus_c(IN) { o[i] = half2((V(0) + V(1)) - V(2), 0.0h); }
kernel void ab_minus_cd(IN) { o[i] = half2((V(0) + V(1)) - (V(2) + V(3)), 0.0h); }
kernel void abc_minus_d(IN) { o[i] = half2(((V(0) + V(1)) + V(2)) - V(3), 0.0h); }
kernel void a_minus_bcd(IN) { o[i] = half2(V(0) - (V(1) + (V(2) + V(3))), 0.0h); }
kernel void a_minus_cbd(IN) { o[i] = half2(V(0) - ((V(1) + V(2)) + V(3)), 0.0h); }
