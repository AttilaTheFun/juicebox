# A Mac's GPU against mtlvk (lavapipe), measured black-box

Measured 2026-12-17 with `exact.swift` (one operation at a time, bit-exact inputs from the CPU, results read from formats
that hold them exactly), the same binary run on a Nimbus macOS VM (xcode_27_2, "Apple Paravirtual device") and in
juicebox's macOS through mtlvk on lavapipe. Models are fitted on the CPU (numpy) to each side's outputs, bit for bit.
Nothing here comes from Apple's shaders or binaries: only public Metal API on inputs we chose, and their outputs.

Why: actool renders an Icon Composer icon on the GPU (RGBA16Float targets with blending, sampled RGBA16Float
textures); Visor's icon on juicebox differed from the Mac's by up to 2 in ~7% of the 1024 px image's channels, ±1 in
~6% of the 120 px icon's pixels after downscaling.

| Operation | Mac (VM) | mtlvk on lavapipe |
|---|---|---|
| Store, no blending: half or float into RGBA16Float, half into BGRA8Unorm | identical | identical |
| Store float into BGRA8Unorm | 4 of 65,536 bytes differ by 1 | |
| Store into RGBA8Unorm_sRGB (encode) | differs in ~5% of bytes, by 1 | (model not fitted yet) |
| Nearest sampling | identical | identical |
| Store float into RGBA16Float (no blending) | rounded toward zero (65,536/65,536) | rounded toward zero |
| Blend into RGBA16Float, `one + one` | sum rounded to nearest even (65,536/65,536) | sum rounded toward zero (65,536/65,536) |
| Blend into RGBA16Float, source over, straight and premultiplied | `RTE16( d·RTE16(1−αs) + RTE16(s·Fs) )`, the destination product unrounded (65,536/65,536 each) | computed in fp32, rounded toward zero (65,536/65,536) |
| Linear sampling of RGBA16Float | weights rounded to 8 fractional bits, result rounded to half (65,224/65,536) | full-precision weights, fp32 result |
| Linear sampling of RGBA32Float | weights rounded to 8 fractional bits (65,404 exact, all within 1e-6) | full-precision weights |
| float `a*b+c` (one statement) | fused: one rounding (65,536/65,536) | multiply, then add |
| float `fma(a,b,c)` | fused | fused |
| float and half `mix(a,b,t)` | `fma(t, b, fma(−t, a, a))` (65,536/65,536 each) | `a·(1−t) + b·t`, unfused |
| float and half `a*(1-t) + b*t` written out | `fma(b−a, t, a)` (65,536/65,536 each) | float: `a + (b−a)·t` unfused; half: neither |
| half `a*b+c` (one statement) | not fused | not fused |
| half `fma(a,b,c)` | fused (65,536/65,536) | rounded twice |
| half `exp` | identical | identical |

The arithmetic differences are about when a multiply and an add fuse: Apple's compiler front end is the same in both
(juicebox compiles the Metal source with macOS's own), so the AIR mtlvk receives is the Mac's; what differs is the GPU
compiler's fusing after it. Next: read the AIR of these kernels (our own source) to tell which AIR operations fuse.

Next: in-shader blending for half-float attachments with the Mac's rounding (metal2vulkan already blends in the
shader for some formats: `extended_blend`, `rotated_blend`), filtering with 8-bit weights for half textures, then the
arithmetic and sRGB models, and actool's icon again.

## Fixed so far (mesa/lavapipe-like-metal.patch)

Blending into RGBA16Float (all four blends 65,536/65,536), float textures' linear weights (RGBA32Float within 1e-6
everywhere). Visor's icon: the 1024 px renders 77,486 → 45,650 pixels differing of 1,048,576; the 120 px icon 924 → 571.

## Fixed in metal2vulkan (AttilaTheFun/metal2vulkan branch like-a-mac)

- `mix` as `fma(t, y, fma(−t, x, x))`; a `half` `fma` by the `float` route, rounded once.
- `spirv::contract`: a `float` multiply fused into the addition it feeds (both contractable, the multiply read once).

With both patches: float arithmetic 262,144 of 262,144 values a Mac's (211,110 before); half 375,058 of 393,216
(341,995). Visor's icon: the 1024 px renders 45,650 → 34,528 pixels differing (2-level differences 1,133 → 139); the
120 px icon 571 → 449.

Still open then: half arithmetic (fusing rules not settled), a half texture's filtered value read as float, blending into
BGRA8Unorm, sRGB encoding (2026-12-28, below).

## A wider survey (ops2: 24 operations, float and half), after both patches

Matching a Mac exactly: `smoothstep`, `saturate`, `fract`, `clamp`, `a + b*c`, `a*b + c*a`, `(a+b)*c + a` (float); half
`sqrt`, `rsqrt`, `log2`, `log`, `sin`, division. Differing (share of 65,536 results the same, largest difference):
float `dot` 46% (dot's own order), `length` 68% (2 ulp), `normalize` 70% (3), `rsqrt` 65% (1), `sqrt` 69% (2), `exp2` 40% (3),
`log2` 45% (4), `pow` 29% (45), `sin` 55% (2), `cos` 55% (3), `a/(b+2)` 72% (2), `1/(a+1)` 90% (1), `exp` 39% (4), `log` 54%
(6): a Mac's GPU's own approximations against lavapipe's. Contraction forms not yet fused here: `a*b - c`, `c - a*b`,
some `c + a*b`. Half: `length`, `normalize`, `dot`, and fused forms (`a + b*c` and the like).

Bit-exact results would need each approximation fitted black-box, function by function: open-ended (Manager asked,
2026-12-18).

## 2026-12-18: blending into 8-bit unorm, filtering exactly, and where the icon still differs

Measured with `exact.swift` and `sample8.swift` (linear sampling of R8Unorm, RGBA8Unorm, BGRA8Unorm and RG32Float, read
as float and as half), on the same kind of VM; every model below matches the Mac's outputs bit for bit (65,536/65,536,
or 16,384/16,384 pixels per channel).

| Operation | Mac (VM) |
|---|---|
| Blend into BGRA8Unorm, source over, straight and premultiplied | in half, as into RGBA16Float: the destination byte read as `RTE16(b/255)`, `RTE16( d·RTE16(1−αs) + RTE16(s·Fs) )`, then written as `round(v·255)` (the half's exact product, to nearest) |
| Linear sampling of a float texture (RGBA32Float, RG32Float) | weights rounded half up to 8 fractional bits; the exact weighted sum of the four texels, rounded once to f32, ties away from zero |
| Linear sampling of RGBA16Float | the same sum rounded to half, ties away from zero, matches 99.72%: the rest are values just below a tie that the Mac rounds down, so its sum is not exact here (not fitted) |
| Linear sampling of an 8-bit unorm texture (R8, RGBA8, BGRA8), read as float or half | the same weights; the exact sum in bytes, rounded half up to 1/16 of a byte (12 bits), then `k/4080` rounded to nearest |
| A float texture's sample read as half (`texture2d<half>` of RG32Float) | the f32 value rounded toward zero |
| half `dot` | `fma` chain in half: each step rounded to half (65,536/65,536); `length` = `RTE16(sqrt(dot))`, `normalize(v)` = `RTE16(v·RTE16(rsqrt(dot)))` |

actool's last step is on the CPU: Core Graphics draws the 1024 px render, as 16-bit unorm Display P3 premultiplied RGBA
(bitmap info 0x1003), into each icon size's 8-bit sRGB context with high interpolation. Captured on both sides (a
`CGContextDrawImage` interposer in actool's `ibtoold`, a re-signed copy in a throwaway VM only), the 1024 px image
differs in 42,716 of its 1,048,576 pixels, by one half-precision step of the value, never in alpha: a dotted lattice
over the background, the glass rim, and lines inside the glyph's shapes. The CPU step itself is Apple's code running
unchanged, so these come from the GPU passes.

## 2026-12-18 (later): pass by pass

(An earlier note here said actool's helper takes another RenderBox path under juicebox. That was wrong: my Mac-side
wrapper ran through /bin/zsh, which SIP protects, so the DYLD_FRAMEWORK_PATH ibtoold gives the helper, the iOS
AssetRuntime frameworks in Xcode, never reached it. With wrapexec.c in its place both sides render the same 118
passes, same textures, same formats; passcapture.m captures every colour attachment after its pass on both.)

| Operation | Mac (VM), measured |
|---|---|
| Linear sampling of a 16-bit float texture (RGBA16Float, RG16Float, R16Float), read as float or half | weights 8-bit (half up, after the coordinate is clamped to the edge texels' centres); each texel's product with its weight truncated toward zero to a multiple of 2^(E - 17), E the largest over the terms of exponent(texel) + exponent(weight); the sum rounded to half, ties away from zero (half1d, half2d, r16f2d, samplers: 1.0) |
| Constant samplers (pixel and normalized coordinates, clamp to edge and to zero) | the same as the API's samplers |
| Nearest sampling across texel boundaries | floor of the coordinate (nearest.swift: identical) |
| half `a*b + c`, `dot` (2 lanes), `length`, `rsqrt`, `/`, ratios, Sobel-like sums, written to RGBA16F and RG16F targets from a fragment shader | as in compute: fused, per-step half `dot`, correctly rounded (fraghalf*.swift) |
| A vertex output interpolated across a quad (varying.swift) | differs from lavapipe almost everywhere, by more than ulps: the Mac snaps vertices to 1/256 pixel; its arithmetic is not fitted yet. Fragment positions identical. |

Under juicebox two of those were wrong in a way the compute tests never showed: lavapipe (NIR) folds an inexact
`f2f32(f2f16(x))`, so a half carried in float reached a render target unrounded (and that store rounds toward zero);
every narrowing to half is now `NoContraction`. And a half `dot` of shuffled lanes was taken for a float one.

Pass by pass (`/root/fit/pass2.py`), the final 1024 RGBA16F went from 38,931 differing pixels to 5,047. The first
pass still differing is RenderBox's distance filter (RG16Float, 433 pixels on the shapes' edges, then growing through
the jump-flood passes); every operation in it, measured alone, matches.

## 2026-12-18 (later): the icon is rendered by a different code path under juicebox

The GPU arithmetic above is not what keeps Visor's icon from being identical. Captured on both sides with the tools
here (all interposed into actool's own processes, public API only):

- actool's ibtoold runs Icon Composer's `ictool --export-build-intermediary fully-specialize-for iOS`, then renders in
  `AssetCatalogAgent-AssetRuntime` (spawnlog.c). Both sides do both; the intermediary is byte-identical.
- The Metal device answers the same on both sides: every public capability (devcaps.swift) and every argument-less
  query the helper made (devanswers.m), apart from ports and registry IDs.
- But the helper takes another path under juicebox. The Mac's RenderBox allocates its layer textures from heaps, at
  exact sizes (842x974, 496x503, ...), with RG16Float plus memoryless RGBA16Float and Depth32Float_Stencil8; under
  juicebox it allocates them directly, at sizes rounded up to multiples of 16 or 32 and about 1.25 times larger
  (1056x1216, 616x624, ...), with RG32Float (passcapture.m's texture log). The Mac's helper also does CoreUI's
  theme/schema work (AppKit appearance), calls `RBDisplayList addShadowStyleWithRadius:offset:color:mode:` and
  `RBShaderLibrary setBinaryArchiveURL:`; juicebox's calls none of them (libobjc's `instrumentObjcMessageSends`).
- Not the host's sysctls: answering as the VM does (6 CPUs, 16 GiB, 16 KiB pages, its brand string; hostlike.c) changes
  nothing. Host differences found (hostinfo.m): page size 4096 v 16384, 8 v 6 CPUs, memory 16.89 v 17.18 GB,
  brand string, no hw.memsize_usable.

So the remaining 38,930 differing pixels (of 1,048,576, one half-precision step each) mostly come from rendering a
different scene: the next step is why the helper doesn't take the Mac's path (its environment: preferences,
AppKit/WindowServer state, the binary archive), not more rounding fixes.

## 2026-12-18 (evening): blending into R8Unorm and RG8Unorm (juicebox#136)

Measured with `r8blend.swift` (R8Unorm, RG8Unorm, RGBA8Unorm, BGRA8Unorm; one/one, source over, one/one-minus-source-colour;
from a half and from a float fragment output; 65,536 pixels each), fitted offline against its inputs. Every model below matches the Mac bit for bit:

| Operation | Mac (VM) |
|---|---|
| Any blend into R8Unorm or RG8Unorm from a **float** output | in f32, the destination term fused: `fma(d, Fd, s·Fs)`, `d = b/255` correctly rounded, written as `round(v·255)` |
| Into RG8Unorm from a **half** output | as BGRA8Unorm: in half, `RTE16( d·RTE16(Fd) + RTE16(s·Fs) )`, `d = RTE16(b/255)` |
| Into R8Unorm from a **half** output, complementary factors (source over) | a lerp in half, rounded once: `RTE16( d + Fs·RTE16(s − d) )` |
| Into R8Unorm from a **half** output, other factors (one/one, one/one-minus-source-colour) | as RG8Unorm |
| Into RGBA8Unorm and BGRA8Unorm, from a float output | as R8Unorm's from a float output, in f32: `fma(d, Fd, s·Fs)`, `d = b/255` |
| Into RGBA8Unorm and BGRA8Unorm, from a half output | RGB as RG8Unorm; alpha, blended alone, with complementary factors as R8Unorm's lerp |

So a Mac blends in the precision of the fragment output, not of the attachment, and a channel it blends alone (R8's red, RGBA's alpha) as a lerp. lavapipe (mesa/lavapipe-like-metal.patch)
now blends R8Unorm and RG8Unorm in float like the four-channel formats, in half only for an output metal2vulkan marks
`RelaxedPrecision` (a Metal `half` output, with like-a-mac), and as the lerp above for one channel.

Visor's icon against the Mac's (rules_applecross's icon_flattened.py under juicebox, like-a-mac, no rcp/rsqrt tables),
differing pixels before → after: 120 px 54 → 42, 152 px 77 → 57, 1024 px any 2,846 → 2,123, dark 3,563 → 2,812,
tintable 326 → 316, Mac 1024 px 2,599 → 2,124; all 16 images 13,176 → 10,602. What remains starts in RenderBox's
distance filter (juicebox#137).
## 2026-12-19: the distance filter (juicebox#137): which order a Mac adds a fast-math half sum in

drawcapture.m records one of actool's draws (the pipeline, its library and function constants, the bytes, buffers
and textures it binds, its outputs) and replay.swift draws it again, alone, from that record. Replaying the first
pass that differs with the Mac's own inputs on both sides: under juicebox it reproduces juicebox's capture, on the
Mac the Mac's, and they still differ (201 and 45 pixels in its two draws). Modelled pixel by pixel, every difference
comes from one thing: the order in which the two fast-math half sums of the shader are added. lavapipe adds them in
the order of the function's AIR; a Mac's compiler reorders them, and with its order the model matches the Mac on every
pixel of both draws. The rest of the pass (half dot, rsqrt, division, the R16Float lookup's filtering, the
comparisons) already matches.

Where the order comes from (reassoc.swift, sumorder/fit.swift with reassoc.spec: sums of known shapes over 16,384 inputs; Metal source
compiled at run time): for a function compiled from source, Metal's front end puts the sum in its order in the AIR,
and the Mac's back end keeps it, so lavapipe already adds it as a Mac does (juicebox and the Mac agree on every probe:
`a + (b + (c + d))` and `(a + b) + (c + d)` become left chains in source order; `a - (b + c)` stays). RenderBox's
library is AIR built ahead of time, whose order the Mac's back end changes again. That order is not LLVM's
Reassociate (stock LLVM 17 to 22 and the Metal toolchain's own `air-opt` give another, and are wrong for 160 of the
201 pixels). Next: learn it black-box from AIR written by hand in chosen orders (`air-as` in the Metal toolchain,
measured on a Mac), then apply it in metal2vulkan's like-a-mac lowering.

### The back end's order, measured (tools/gpu-precision/sumorder)

sumorder/build.swift makes AIR whose sums are exactly as written (the probe source at -O0, without -O0's `optnone`, then
`mem2reg` only, assembled with the Metal toolchain's `air-as`); sumorder/run.swift runs it on a GPU over 16,384 chosen
inputs, sumorder/fit.swift finds the evaluation order of each sum, and sumorder/interp.swift runs any AIR on the CPU in the
order it is written, to check a predicted order against the GPU. On a Nimbus Mac VM (Xcode 27.2's Metal toolchain):

- The back end reorders the sums of any AIR it optimizes (an `optnone` function it leaves as written). AIR that the
  toolchain's `air-opt -O2` has already ordered it keeps as is.
- Sums of plain terms (loads, products): the Mac's order is exactly what `air-opt -passes=reassociate,instcombine`
  gives, for every shape tried (chains either way, pairs, sums minus sums, Sobel-like six-term sums, doubled terms;
  0 of 16,384 items differ in each).
- Terms behind `select(0, x, c)`: the order depends on the conditions. Each term on its own condition: kept as
  written. All on one condition: as plain terms. Terms on two conditions: each condition's terms summed together (as
  plain terms), the two sums combined as written. With conditions combined by `&&` the grouping is neither, and not
  yet fitted.
- RenderBox's distance seed (whose terms are samples behind `&&`-combined bounds): its AIR put through
  `air-opt -passes=reassociate,instcombine` and replayed under juicebox (lavapipe adds in the AIR's order) differs
  from the Mac in 149 + 24 pixels, down from 201 + 45. The rest is the select grouping above, still open.
- With RenderBox's layout (sumorder/set5.metal, built with `SUMORDER_PRE=mem2reg,simplifycfg`: its neighbours loaded
  in its order, bounds from float compares of a position, corners in bounds by `all()` and `&&` of the sides' lanes)
  the Mac adds the two sums exactly as it adds the distance seed's: gx = (((R2 - (L2 + TL)) + TR) - BL) + BR,
  gy = ((D2 - ((U2 + TL) + TR)) + BL) + BR. That also settles the second sum's order, which the pixels left open.
- Changing one thing at a time (sumorder/set6.metal): the order the selects are made in, the corners' conditions
  written as `all()`, `&&` or `&`, and the loads placed before or after the bounds change nothing; the order of the
  loads and the bounds' source (float compares, or the flags directly) change the order. The toolchain's
  `reassociate,instcombine` predicts none of these six (sumorder/interp.swift): the back end ranks the terms
  otherwise than LLVM's Reassociate. Next: fit that ranking on these probes.
- Three-term sums `(t0 + t1) + t2` over two kinds of term, each in both definition orders (sumorder/set7.metal, 42
  kernels): the pair the Mac adds first is the two terms defined earliest when the terms are of one kind (loads,
  doubled loads, or loads selected on the same kind of condition); a term selected on a condition (a flag, `all()`,
  `&&`, a float compare) is added after plain and doubled loads whatever the order. That is LLVM's rule (rank by
  definition, operations ranked above what they read, the two lowest-ranked terms first), with the conditions'
  computation counted; a model of it with the AIR's own instructions matches 33 of the 42 but not the rest, nor
  set 6, so the back end ranks over its own lowered form of the function (its casts, bool vectors and intrinsic
  calls are not the AIR's). Still open.
- One selected term against plain loads (sumorder/set8.metal, 48 kernels: the condition from the flags through 0 to 5
  integer steps, compared as an integer or as a float, before or after the loads): LLVM's ranking, exactly, in 46 of
  the 48. Loads (and the float conversion's call) ranked by position, every other operation one above what it reads,
  a select one above both its condition and its value.
- What LLVM's ranking alone does not give: after the toolchain's Reassociate, InstCombine's `(X - Y) - Z ->
  X - (Y + Z)` changes the rounding, and with it RenderBox's order follows from a chain of its sides, then its corners
  in load order. And sums of selected terms are not one sum to the Mac when their conditions differ (set 3: each
  term on its own condition is added as written); terms on one condition are summed together first. Where the
  conditions come from (flags, float compares, a fragment's position) changes that, and is the next probe.

### The rule (sets 9 and 10)

- Selected terms whose conditions differ from thread to thread (sumorder/set9.metal: the thread's index; set10.metal:
  RenderBox's layout with a position from the thread's index) are added in this order, exactly (0 of 4,000 items
  wrong in every kernel of set 10, both sums):
  1. LLVM's Reassociate ranks: values that read memory (loads, sample calls) ranked by position; Metal's pure
     intrinsics (`air.all`, `air.convert`, ...) and every other operation one above what they read; a negation not
     counted. The sum's terms are sorted by rank and added as a chain, the two lowest first.
  2. Then InstCombine's `(X - Y) - Z -> X - (Y + Z)`, which regroups consecutive subtractions.
  For RenderBox's distance seed (samples left, right, up, down, then the corners) this gives the two orders the Mac
  uses, gx = (((R2 - (L2 + TL)) + TR) - BL) + BR and gy = ((D2 - ((U2 + TL) + TR)) + BL) + BR.
- Uniform conditions (from a constant buffer) work otherwise: three terms selected on one uniform condition are
  added as plain terms are, but on three different uniform conditions as written (set 9), and the flag-based
  kernels of sets 5 to 8 differ from the rule above. Not fitted yet.

### In mtlvk (metal2vulkan#3)

metal2vulkan's like-a-mac lowering now reorders fast-math sums by the rule above (`spirv::reassoc`). It leaves two
kinds of sum as they are: one already shaped as a chain (an optimized library's sums are in the back end's order
already, and reordering them by ranks taken on the SPIR-V instead made Visor's icon far worse, 63,393 pixels), and
one with a term selected on a uniform condition (not fitted). Measured against the Mac VM:

| | before | after |
|---|---|---|
| RenderBox's distance filter, replayed with the Mac's inputs (pixels differing, two draws) | 201 + 45 | 0 + 0 |
| Visor's icon (pixels differing) | 10,602 | 10,591 |

The rest of the icon's difference is upstream of the distance filter (its input texture already differs) and in the
gaps still open: BGRA8 blending, sRGB encoding, and rcp/rsqrt.

## 2026-12-19: float32 rcp and rsqrt (a model fitted black-box)

Pass by pass after the sums (Visor's icon through actool, the Mac VM's passes against juicebox's, passcapture.m): of
122 render passes 64 are identical. The first to differ inside RenderBox's distance filter are its later stages
(specializations of `filter_distance_fragment` whose names here are `fpba2ea…` and `fpba2ja…`). Replayed alone with the
Mac's own inputs (drawcapture.m, replay.swift), three of their draws still differ: 4, 567 and 750 pixels. Each
normalizes a float2 by `fast_rsqrt(dot(v, v))`. With a Mac's measured rcp and rsqrt in lavapipe instead of llvmpipe's
own, all three are exact.

### What was measured

- **The machine:** a Nimbus macOS VM, macOS 27.0.1 (26A434), Xcode 27.2. Its Metal device is "Apple Paravirtual
  device" (an Apple M5 Ultra host). Measured on 2026-12-19.
- **The program:** sweep.swift: `1.0f / x` and `rsqrt(x)` in a compute kernel, compiled from source with
  `makeLibrary(source:)` (Metal's default fast math), on inputs we chose. Only public API was used.
- **The inputs:** every float of [1, 2) and of [2, 4) for rsqrt, and of [1, 2) for rcp (2^23 each). Further binades
  checked that only the mantissa matters, and for rsqrt the exponent's parity: rsqrt on [4, 8), [2^-7, 2^-6) and
  [2^-14, 2^-13), and rcp on [2, 4), are the first binades' outputs scaled exactly.

### What it showed

| | correctly rounded | largest error | the model reproduces |
|---|---|---|---|
| rcp, [1, 2) | 89.651% | 0.72 ulp | 99.709% |
| rsqrt, [1, 2) | 95.591% | 0.82 ulp | 99.827% |
| rsqrt, [2, 4) | 95.756% | 0.75 ulp | 99.843% |

### The model, and how it was fitted

mathfit.swift fits the model from sweep.swift's outputs and writes mesa's `lp_bld_apple_math_model.h`:

- **The error:** the GPU's output against the correctly rounded value, in units in the last place of that value.
- **The fit:** a quadratic in the position within each of 256 equal segments of the mantissa, by least squares, per
  function and binade.
- **The model's value:** `RN(f(x) + e(x) · ulp(RN(f(x))))`, with f in double.
- **Its size:** 2,304 coefficients. No measured output is in the repository, and the measured outputs stay private.

What the model misses (0.16–0.29% of the floats) lies within a few thousandths of an ulp of a rounding midpoint, and
doesn't depend on the input's low bits. It is the hardware's own fixed-point rounding, which no smooth function
reproduces: no polynomial of degree 2 or 3 per segment matches every float, but one with about 2^-5 ulp of slack
does. That part isn't fitted.

### In lavapipe

lavapipe makes its rcp and rsqrt tables from the model when it starts (mesa/README.md). Division is `a · rcp(b)` and
sqrt is `x · rsqrt(x)`, as measured before. Against the Mac:

| | llvmpipe's own | the model | measured tables (private) |
|---|---|---|---|
| distance-filter draws replayed with the Mac's inputs (pixels differing) | 4 + 567 + 750 | 0 + 0 + 0 | 0 + 0 + 0 |
| Visor's icon (pixels differing, 16 images) | 10,591 | 10,582 | 10,580 |

So rcp and rsqrt account for few of the icon's remaining pixels. (The earlier note that the distance filter's input
texture differs was about another capture: here every pass before these draws is identical.)

## 2026-12-19: a `half` output from a float, stored into an 8-bit unorm attachment

Pass by pass, RenderBox's blur into a BGRA8Unorm texture (Visor's icon, the first pass of the third command buffer: 659
pixels) differs with the Mac's own inputs too (replay.swift: 316 + 329 + 14 pixels over three draws, ±1 code). Its
fragment function samples, sums in float and returns `half4`. An emulation of the draw from its captured inputs with
the measured rules (8-bit sampling, a float sum) reproduces juicebox's output exactly, and the Mac's in every pixel
(0 of 39,336 differ) only if the sum is stored without first being rounded to half.

store8.swift measures it on our own shader, on the Mac VM above. A 256 x 256 quad writes one value per pixel: every
half, and floats spread around the midpoints between codes. Four outputs are measured:

- `half`: a half output of halves;
- `float`: a float output;
- `narrow`: `return half4(f)` with `f` a float;
- `narrow` again, blended by one and zero, and by source over.

Each goes into R8Unorm, RGBA8Unorm, BGRA8Unorm and RGBA16Float.

| | Mac | juicebox (lavapipe) |
|---|---|---|
| `narrow` into an 8-bit unorm format, not blended or blended by one and zero | `round(f · 255)`: the float, never rounded to half (all 26,821 inputs where the two differ) | `round(half(f) · 255)`: differs in those 26,821 |
| `narrow` into an 8-bit unorm format, source over | in half: the half blend above, from `half(f)` (100%) | the same |
| `narrow` into RGBA16Float | `half(f)`, rounded to nearest | the same |
| `float` into an 8-bit unorm format | the exact product rounded to nearest | 127 of 65,536 differ: lavapipe rounds the `f32` product, so `x.4999…` goes up |
| `half` into RGBA16Float | a NaN's own bits | 2,044 differ: lavapipe canonicalizes a NaN to `0x7e00` |

So where an 8-bit unorm attachment stores the source as it is, the Mac's compiler drops a narrowing to half that only
feeds the output. To match it, metal2vulkan's like-a-mac lowering has to store the float there.

In mtlvk (metal2vulkan#4): under like-a-mac, a `half` output narrowed from a `float` is stored as the `float` into
such an attachment. store8's narrowed cases then match its `float` ones (127 values each, the `f32` product's ties),
RenderBox's blur draws replayed with the Mac's inputs go from 316 + 329 + 14 pixels to 0, and Visor's icon (16
images) from 10,582 pixels differing to 10,000.

## 2026-12-19/20: how a Mac interpolates a vertex output (varying.swift, varyfit.swift)

Most of Visor's icon's remaining difference comes from interpolated vertex outputs. On varying.swift's quad, juicebox's
`uv` differs from the Mac's in 92–94% of pixels (median 19 ulps); fragment positions are identical. The probes:
varying.swift draws axis-aligned quads, single triangles, and quads through a 1024 × 1024 viewport, whose window
positions are exact:
- power-of-two sizes, with representable or awkward uv;
- quads shifted by 1/256 px;
- quads whose attribute starts at 0;
- widths of 500 and 300 px.

Measured on the Mac VM above (macOS 27.0.1, Apple Paravirtual device, 2026-12-19/20), black-box, on our own shader.

| Finding | Evidence |
|---|---|
| Window positions snap to 1/256 px, rounded to nearest | every case; unsnapped models are off by hundreds to thousands of ulps |
| With exactly representable vertex values and power-of-two geometry, the interpolation is exact | p2, p2_shift, p2_unit: 262,144 of 262,144 pixels, both channels |
| It works per 32 × 32 pixel tile: a value at the tile's corner (integer pixel position), rounded to nearest, then the gradients times the pixel centre's offset from the corner, added and rounded toward zero | the error repeats every 32 columns with a per-tile offset; with that model p2_frac, p2_d and p2_d2 are exact (100% both channels) |
| The plane is taken from the triangle's third vertex, with attribute differences rounded to float | p2_frac's v: 50% → 100% |

The tile model on the general cases (quads of other sizes, single triangles): 78.9% of values bit-exact on average
(varyfit's `tile32`). The misses were whole tiles whose corner value is about one ulp off, from gradients that aren't
exactly representable. Ruled out along the way:
- plane equations anchored at the origin, a vertex, the bounding box, or 8–64 px tiles (other than the 32-px tile at its corner);
- float barycentrics;
- fixed-point barycentrics, 2⁻¹⁸ to 2⁻²⁸;
- the perspective path;
- truncated multipliers;
- fixed-point grids;
- guard-bit and alignment-truncating adders;
- the Mac's shader reciprocal (its float rcp, the table from "float32 rcp and rsqrt", rounded or not);
- barycentric setup through 1/(2·area) in float.

### 2026-12-20: the setup (rprobe.swift, gprobe.swift, planefit.swift; varyfit's `tile25`)

A four-hour spike on the tile's corner value, with two more probes on the same kind of Mac VM (macOS 27.0.1, Apple
Paravirtual device), black-box, on our own shaders:
- rprobe.swift draws 96 right triangles whose gradient numerators are exact (widths and heights on the 1/256 grid), so
  only the reciprocal of the area can round;
- gprobe.swift draws 64 general triangles with attributes in [0, 1), [0, 1000), [500, 501) and [−1, 1).

| Finding | Evidence |
|---|---|
| The doubled area D (in 1/256-px units, exact) is rounded to 25 bits, and its reciprocal R is rounded to 25 bits | rprobe: from each triangle's tiles, the interval of gradients consistent with all its pixels; RN25(1/RN25(D)) is inside for 86 of 96 triangles; the other 10 are about one 25-bit ulp away |
| Gradients are N·R with the exact numerators N (attribute differences in float times exact edge lengths) | rprobe and gprobe; rounding N to 24–27 bits, or computing it from float products, scores lower |
| The tile's corner value is RN32(a0 + RN27(A·(tx − x0) + B·(ty − y0))), from the unrounded gradients | g500's last tile row (+2⁻²⁷ although the exact value is representable) and g300o: exact |
| The in-tile steps are RN32(A) and RN32(B); the pixel's value is RZ(C + a·dx + b·dy) | every tile of tri_a and tri_b fits RZ(C + a·dx + b·dy) for float a, b and some C; g500's step is RN32 of its 25-bit-reciprocal gradient |
| Window positions come from the viewport transform in float, then snap to 1/256 px | gprobe 84.7% → 87.7% |

Bit-exact with this model (`tile25`; planefit.swift for the two new probes):

| Cases | `tile32` | `tile25` |
|---|---|---|
| varying.swift, all 16 cases (32 channels) | 86.8% | 92.8% |
| varying.swift, the 7 original cases | 78.9% | 84.8% |
| g500, g300o (and g300's u) | 51–100% | 100% |
| rprobe (96 right triangles) | | 96.4% of pixels (99.7% within 1 ulp); 167 of 192 channels entirely |
| gprobe (64 general triangles) | | 87.7% of pixels (97.7% within 1 ulp) |

Not exact: most remaining misses come from R. In rprobe, for all but 6 of the 192 channels some single R makes every
pixel follow the model, but for about one triangle in ten that R is one 25-bit ulp away from RN25(1/RN25(D)). It looks like an unrounded
approximation of 1/D landing on the other side of a rounding boundary; its error doesn't follow D's mantissa smoothly
in the 96 samples. Reproducing it would mean measuring the reciprocal unit itself, and that unit is not reachable from a
shader. A wrong R costs about 1 ulp, more where the value cancels toward zero (a few ulps on tiles near a zero
crossing, gprobe). tri_b (43–51%) looks like such a triangle: its steps need R about 0.75 of a 25-bit ulp above the model's.

For lavapipe this means:
- in setup (`lp_state_setup.c`): the viewport transform in float, positions snapped to 1/256 px, the third vertex as
  base, float attribute differences, D and R rounded to 25 bits, gradients in double;
- per pixel (`lp_bld_interp.c`): the 32-px tile corner's value as above, then the in-tile sum rounded toward zero;
- only for w = 1, since perspective wasn't measured.

The measured outputs (Mac VM, our shaders) are kept with the session that measured them, as for the earlier probes.

## 2026-12-20 (evening): the icon's first pass, and blending from float outputs (replaypass.swift, blend16f.swift, blend32.swift)

On the same kind of Mac VM (macOS 27.0.1, Apple Paravirtual device), black-box, through the public Metal API only.
Captures of actool's own draws in the Mac VM came from drawcapture.m interposed into a copy of the agent re-signed ad
hoc (library validation otherwise refuses the interposer); the original was restored.

- **Pass by pass after the interpolation model (#162):** 73 of the icon's 122 render passes are identical. Every draw
  replayed alone with a Mac's inputs gives an exact colour attachment 0: the distance filter's draws and the first
  pass's path draws (their other attachments weren't compared). The
  remaining differences are inherited, starting in the first pass (616×624 RGBA16Float, 14 px at ±1).
- **Whole-pass replay:** drawcapture.m's `DRAWCAP_PASS=<W>x<H>` records every draw of a pass, including those without
  a fragment function (the path edges, drawn as lines into the stencil), and its depth and stencil attachment.
  replaypass.swift replays them in order with their stencil tests. On the Mac its output is the captured pass output
  byte for byte.
- **Under juicebox:** colour attachment 0 is exact through draw 9 and differs from draw 10, the second accumulator
  draw, which reads attachment 1. Attachment 1 (RG32Float, the paths' coverage, green) is exact through the stencil and
  interior draws and differs from draw 6, the first exterior draw. That draw computes antialiased coverage at the path
  edges, and the coverage is off by tens to hundreds of ulps there. Not yet explained: derivatives and the edge-distance
  arithmetic are the next suspects.

| Finding | Evidence |
|---|---|
| A float output blended into RGBA16Float is computed in float32 with the destination term fused, `fma(d, Fd, RN32(s·Fs))`, and stored rounded toward zero | blend16f.swift: 262,144 of 262,144 values for premultiplied source-over, straight source-over and addition. The half-output form (exact.swift) matches about half |
| Addition (one, one) into RG32Float, RGBA32Float and R32Float is float32 addition rounded to nearest | blend32.swift: 65,536 of 65,536 each |
| Straight source-over into RG32Float and RGBA32Float is `fma(d, 1−α, RN32(s·α))` | blend32.swift: 65,522 of 65,536 (R32Float differs: best `d + (s − d)·α`, 54,581) |

lavapipe now blends a float output into a 16-bit float attachment in that form (mesa/README.md). Under juicebox
blend16f.swift then matches the Mac in all 262,144 values of each blend, up from about half. Visor's icon is unchanged at
9,137 differing pixels: none of its blends of that kind fell differently.

## 2026-12-28: mipmap levels, sRGB and perspective (mips.swift, levels-between.swift, srgb-and-perspective.swift)

On the same kind of Mac VM, black-box, through the public Metal API only, on inputs we chose. The models were fitted
outside the repository; the Mac's outputs stay with the session that measured them.

| Finding | Evidence |
|---|---|
| A 2D texture's level: of a footprint edge's longer part M and shorter part m (in texels), its length is max(M + 3/16 m, 49/64 M + 21/32 m); the longer edge counts | mips.swift, 800 footprints: with the next two rows, 796 exact |
| The length's logarithm is a line between its values at 1, 5/4, 3/2, 7/4 and 2, which are 0, 330, 599, 827 and 1024 of 1024 | the same |
| The level is rounded to 1/256 | the same; the other 4 are 1/256 off |
| `generateMipmaps` is a linear sample stored as its format stores | RGBA8Unorm 93,356 of 93,356 bytes; RGBA16Float all; sRGB color 69,915 of 70,017 bytes |
| An 8-bit unorm value stored without blending is the nearest code, halves up | 3,145,728 of 3,145,728, 261,120 of them within 512 steps of 1.2e-7 of a tie |
| An sRGB code is read as RN(L · 4095) / 4095, L its linear value | 256 of 256 |
| A color is written to sRGB as the code nearest that of RN(x · 4095) / 4095 | 3,142,674 of 3,145,728, 522,240 of them within 0.4% of a threshold |
| Straight source-over onto sRGB is computed in float from the 12-bit destination and written the same way | 99.88% |
| A linear sample of an sRGB texture is the exact sum of its 12-bit texels by weights in 1/256, rounded half up to 1/4095; its alpha to 1/4080 | 196,567 of 196,608 color values, alpha all |
| Between two levels, a sample of an sRGB texture is the two levels' 12-bit values mixed by the level's fraction, rounded half up to 1/4095; one of RGBA8Unorm, to 1/4080 | levels-between.swift, 24 pairs of codes at 513 levels each: 36,936 of 36,936 color values, 49,248 of 49,248 |
| A level that the shader names (`level(x)`) is cut to 1/64, not rounded to 1/256 | the same. lavapipe does it too since 2026-12-29's change, for 2D textures, as measured |
| In perspective, q = 1/w (float) has a plane as in `tile25`, and so has RN32(a · q); the pixel's value is RZ(plane of a·q) · rcp(RZ(plane of q)) | 48 random triangles, w from 0.5 to 20: 1/w within 1 ulp for over 90% of the pixels in 41 of them |
| A triangle is not clipped at the viewport's edge | the same planes hold for triangles that leave it by up to 10% (farther wasn't measured) |
| Which pixels small and thin triangles cover | 4,000 onto 256 × 256 pixels: juicebox's already identical |

Not measured: which pixels of a 2 × 2 block at a triangle's edge decide its level, a texture of more than two
dimensions, anisotropy, perspective with several samples, the interpolated depth.
