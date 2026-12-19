// sumorder set 7 (generated, 42 kernels): three-term sums over two kinds of term, each in both load orders (built with
// SUMORDER_PRE=mem2reg,simplifycfg); which pair the GPU adds first names the two lowest-ranked terms.
// Kinds: L a load, D a doubled load, F selected on a flag, A on all() of a bool2, N on && of two flags, C on a float
// compare.
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
#define CONDS bool f0 = (flags & 1) != 0, f1 = (flags & 2) != 0; bool2 b2 = bool2(f0, f1); bool fc = float(flags) * 0.5f > 1.0f;
kernel void k_LLL_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0; half t1 = x1; half t2 = x2; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLL_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = x2; half t1 = x1; half t0 = x0; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLD_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0; half t1 = x1; half t2 = x2 * 2.0h; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLD_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = x2 * 2.0h; half t1 = x1; half t0 = x0; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLF_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0; half t1 = x1; half t2 = select(0.0h, x2, f0); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLF_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, f0); half t1 = x1; half t0 = x0; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLA_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0; half t1 = x1; half t2 = select(0.0h, x2, all(b2)); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLA_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, all(b2)); half t1 = x1; half t0 = x0; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLN_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0; half t1 = x1; half t2 = select(0.0h, x2, f0 && f1); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLN_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, f0 && f1); half t1 = x1; half t0 = x0; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLC_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0; half t1 = x1; half t2 = select(0.0h, x2, fc); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_LLC_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, fc); half t1 = x1; half t0 = x0; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDD_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0 * 2.0h; half t1 = x1 * 2.0h; half t2 = x2 * 2.0h; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDD_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = x2 * 2.0h; half t1 = x1 * 2.0h; half t0 = x0 * 2.0h; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDF_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0 * 2.0h; half t1 = x1 * 2.0h; half t2 = select(0.0h, x2, f0); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDF_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, f0); half t1 = x1 * 2.0h; half t0 = x0 * 2.0h; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDA_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0 * 2.0h; half t1 = x1 * 2.0h; half t2 = select(0.0h, x2, all(b2)); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDA_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, all(b2)); half t1 = x1 * 2.0h; half t0 = x0 * 2.0h; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDN_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0 * 2.0h; half t1 = x1 * 2.0h; half t2 = select(0.0h, x2, f0 && f1); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDN_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, f0 && f1); half t1 = x1 * 2.0h; half t0 = x0 * 2.0h; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDC_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = x0 * 2.0h; half t1 = x1 * 2.0h; half t2 = select(0.0h, x2, fc); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_DDC_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, fc); half t1 = x1 * 2.0h; half t0 = x0 * 2.0h; o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_FFF_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, f0); half t1 = select(0.0h, x1, f0); half t2 = select(0.0h, x2, f0); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_FFF_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, f0); half t1 = select(0.0h, x1, f0); half t0 = select(0.0h, x0, f0); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_FFA_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, f0); half t1 = select(0.0h, x1, f0); half t2 = select(0.0h, x2, all(b2)); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_FFA_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, all(b2)); half t1 = select(0.0h, x1, f0); half t0 = select(0.0h, x0, f0); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_FFN_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, f0); half t1 = select(0.0h, x1, f0); half t2 = select(0.0h, x2, f0 && f1); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_FFN_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, f0 && f1); half t1 = select(0.0h, x1, f0); half t0 = select(0.0h, x0, f0); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_FFC_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, f0); half t1 = select(0.0h, x1, f0); half t2 = select(0.0h, x2, fc); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_FFC_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, fc); half t1 = select(0.0h, x1, f0); half t0 = select(0.0h, x0, f0); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_AAA_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, all(b2)); half t1 = select(0.0h, x1, all(b2)); half t2 = select(0.0h, x2, all(b2)); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_AAA_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, all(b2)); half t1 = select(0.0h, x1, all(b2)); half t0 = select(0.0h, x0, all(b2)); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_AAN_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, all(b2)); half t1 = select(0.0h, x1, all(b2)); half t2 = select(0.0h, x2, f0 && f1); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_AAN_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, f0 && f1); half t1 = select(0.0h, x1, all(b2)); half t0 = select(0.0h, x0, all(b2)); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_AAC_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, all(b2)); half t1 = select(0.0h, x1, all(b2)); half t2 = select(0.0h, x2, fc); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_AAC_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, fc); half t1 = select(0.0h, x1, all(b2)); half t0 = select(0.0h, x0, all(b2)); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_NNN_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, f0 && f1); half t1 = select(0.0h, x1, f0 && f1); half t2 = select(0.0h, x2, f0 && f1); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_NNN_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, f0 && f1); half t1 = select(0.0h, x1, f0 && f1); half t0 = select(0.0h, x0, f0 && f1); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_NNC_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, f0 && f1); half t1 = select(0.0h, x1, f0 && f1); half t2 = select(0.0h, x2, fc); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_NNC_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, fc); half t1 = select(0.0h, x1, f0 && f1); half t0 = select(0.0h, x0, f0 && f1); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_CCC_fwd(IN) { CONDS half x0 = V(0); half x1 = V(1); half x2 = V(2); half t0 = select(0.0h, x0, fc); half t1 = select(0.0h, x1, fc); half t2 = select(0.0h, x2, fc); o[i] = half2((t0 + t1) + t2, 0.0h); }
kernel void k_CCC_rev(IN) { CONDS half x2 = V(2); half x1 = V(1); half x0 = V(0); half t2 = select(0.0h, x2, fc); half t1 = select(0.0h, x1, fc); half t0 = select(0.0h, x0, fc); o[i] = half2((t0 + t1) + t2, 0.0h); }
