# lavapipe for mtlvk

mtlvk runs Metal on Vulkan; on a machine without a GPU, Vulkan is Mesa's lavapipe. One patch makes its blending, filtering and some math round
as a Mac's GPU does (measured black-box, tools/gpu-precision/FINDINGS.md):

- `lavapipe-like-metal.patch` (Mesa 26.2.4), measured on tools/gpu-precision's exact.swift against a Mac VM:
  - a blended color converted to half rounds to nearest even, where llvmpipe rounded toward zero (its own comment:
    "XXX: For GL, would prefer rounding towards nearest(-even)"); a plain store keeps rounding toward zero, as a Mac's;
  - a blend into a 16-bit float attachment takes a Mac's form. From a half output, each factor and the source term are
    rounded to half, the destination term isn't, and the sum is rounded to half. From a float output, it's computed in
    float32 with the destination term fused, `fma(d, Fd, s·Fs)`, and stored rounded toward zero (blend16f.swift:
    262,144 of 262,144 values for premultiplied and straight source-over and for addition, where the half form matched
    about half);
  - a blend into an 8-bit unorm RGBA or BGRA attachment does the same in half precision, through llvmpipe's float
    blend path (the sRGB formats'), the destination read as the half nearest its code and the result written as the
    code nearest it (one- and two-channel 8-bit formats not yet: juicebox#136);
  - linear filtering, every weight rounded half up to 1/256 after the coordinate is clamped to the edge texels'
    centres: a float texture's exact weighted sum rounded once to f32, ties away from zero; a 16-bit float texture's
    products each truncated to a multiple of 2^(E - 17) (E the largest of the terms' texel-plus-weight exponents),
    their sum rounded to half, ties away; an 8-bit unorm texture's sum in bytes rounded half up to 1/16 of a byte
    (llvmpipe's 8-bit AoS sampling is off for these), and between two mipmap levels again to 1/16;
  - 8-bit sRGB in a Mac's 4,096 linear steps (k / 4095): a texel is read as the step nearest its linear value, a linear
    sample is rounded half up to a step, and a color is stored as the code nearest that of its step, blended or not.
    llvmpipe's polynomials are off by up to 0.35 of a code. An 8-bit unorm value stored without blending is the nearest
    code, halves up. Between two mipmap levels of an sRGB texture the rule is the same (levels-between.swift);
  - a 2D texture's level of detail: a footprint edge's length is, of its longer part M and shorter part m, the larger
    of M + 3/16 m and 49/64 M + 21/32 m, its logarithm is taken from a line between five points, and the level is
    rounded to 1/256; a level that the shader names is cut to 1/64. Measured on plain 2D textures; cube maps and 2D
    arrays, which weren't measured, get the same, and 1D and 3D textures keep llvmpipe's;
  - float32 reciprocal, reciprocal square root, division and square root as a Mac's: measured a function of the
    mantissa (and, for rsqrt, the exponent's parity), `a / b = a · rcp(b)`, `sqrt(x) = x · rsqrt(x)`
    (`lp_bld_apple_math.c`). Their values come from a table per function and binade, one float per mantissa, made when
    lavapipe starts (in under 0.1 s) from a model fitted black-box to a Mac's outputs: `lp_bld_apple_math_model.h`,
    2,304 coefficients written by tools/gpu-precision's mathfit.swift, which reproduce a Mac's value for 99.71% (rcp)
    and 99.83–99.84% (rsqrt) of the floats, where the correctly rounded value is it for 89.7% and 95.6–95.8%. Its
    provenance (the Mac, the inputs, the fit) is in tools/gpu-precision/FINDINGS.md, "float32 rcp and rsqrt".
    `JUICEBOX_APPLE_MATH=off` leaves the four llvmpipe's own. For measuring only, `$JUICEBOX_APPLE_MATH_DIR` names a
    directory of measured tables to read in the model's place (sweep.swift's outputs on a Mac: `rcp.b0.bin`,
    `rsqrt.b0.bin`, `rsqrt.b1.bin`, 32 MB each). Those are a Mac GPU's outputs: keep them private like Apple's other
    files (never in this repository, juicebox's runtime or any cache). lavapipe says once on stderr which it uses
    (`juicebox lavapipe: …`). Compiled code reads the tables at fixed addresses, so llvmpipe's disk cache keys on
    their source (off, the model's coefficients, or the directory) and on `JUICEBOX_PERTURB`.

  - on aarch64, a conversion to half that rounds to nearest even (no rounding given, or rtne) is the CPU's own
    (`fptrunc`: FCVT under the default FPCR), its NaNs made the canonical `0x7E00` with their sign as NIR's lowering
    made them, where llvmpipe had NIR lower every one (`nir_lower_fp16_casts`) to an if/else of integer operations.
    The same bits (Visor's 16 Icon Composer images byte for byte either way), but shaders holding thousands of
    conversions (metal2vulkan's like-a-mac lowering keeps every narrowing to half) went from 596,000 LLVM instructions
    and 13.7 s to compile to 163,000 and 0.27 s; a cold desktop login with like-a-mac from 52.5 s to 8.4 s (6.9 s without).

  - vertex outputs interpolated as a Mac's GPU interpolates them (`lp_apple_interp.c`, `lp_bld_interp.c`; the model is
    tools/gpu-precision's FINDINGS, "how a Mac interpolates a vertex output", varyfit.swift's `tile25`). A triangle's
    plane is based on its third vertex as drawn, from positions snapped to 1/256 px. Its doubled area and that area's
    reciprocal are each rounded to 25 bits, and the gradients are computed in double. A pixel takes its 32 × 32 tile's
    corner value, rounded to nearest, then adds the in-tile steps and truncates the sum. In perspective, 1/w and each
    input times 1/w have such a plane, and a pixel's value is the second times the reciprocal of the first. A triangle
    that leaves the viewport by up to 4 times its size isn't clipped at its edge (llvmpipe's new vertices made other
    planes) but cut by the scissor, as is every triangle on a Mac. This applies only to single-sampled drawing, at the
    pixel's centre; anything else keeps llvmpipe's plane. llvmpipe's linear rasterizer (its rectangle and span fast paths) is off while this is on.
    `JUICEBOX_APPLE_INTERP=off` leaves llvmpipe's interpolation, and llvmpipe's disk cache keys on the setting.
    Measured under juicebox against a Mac VM:
    - varying.swift's 16 cases: 89.5% of u and 94.5% of v values bit-exact (13.0% and 23.7% before). The
      power-of-two cases, g500 and g300o are exact.
    - Visor's icon: 9,137 differing pixels (10,000 before); rendering took 19 s against 17 s (one run each).
    It isn't exact because the Mac's reciprocal of the area is one 25-bit unit off for about one triangle in ten.

  - a compute shader may use 128 KiB of shared memory, where llvmpipe says 32 KiB. A Mac's limit is 32 KiB too, and
    mtlvk still tells apps that, but metal2vulkan keeps the scratch of the simdgroups it emulates in the same memory.
    macOS's own blur (32 × 32 threads, 32 simdgroups) had room for 31 and was refused, so the shadow of a text or an
    image, and `.blur()`, were missing from every window (docs/burndown.md, S44).

  Measured 2026-12-28 against a Mac VM (mips.swift, srgb-and-perspective.swift; values that differ, before → now): sRGB
  texels 254 → 0 of 256, sRGB stores 289,080 → 3,067 of 3.1 million, blends into sRGB 325,036 → 3,748 of 4.2 million,
  linear sRGB samples 262,115 → 41 of 262,144, mipmaps made from RGBA8Unorm about 14% → 0 of 93,356, levels of detail
  1,268 → 8 of 1,600, samples between two levels 728 → 3 of 800.

  Every case above but the interpolation now matches a Mac in all of the measured values (tools/gpu-precision:
  exact.swift, sample8.swift, half1d/half2d/r16f2d.swift); before the patch, for example, 32,668–41,107 of 65,536 blended RGBA16Float values did.

Built on arm64 Ubuntu 26.04, against LLVM 22 (Ubuntu's own lavapipe's) and with the X11 and Wayland platforms (without
them mtlvk took a path that wrote garbage):

```sh
meson setup build --native-file native.ini -Dprefix=/opt/juicebox-mesa -Dbuildtype=release -Dgallium-drivers= \
  -Dvulkan-drivers=swrast -Dplatforms=x11,wayland -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false \
  -Dgles1=disabled -Dgles2=disabled -Dllvm=enabled -Dshared-llvm=enabled -Dvideo-codecs= -Dvulkan-layers= -Dtools= \
  -Dbuild-tests=false    # native.ini: [binaries] llvm-config = '/usr/lib/llvm-22/bin/llvm-config'
```

and used with `VK_ICD_FILENAMES=/opt/juicebox-mesa/share/vulkan/icd.d/lvp_icd.aarch64.json` in mtlvk's environment.
Clear mtlvk's pipeline cache (`~/.cache/metal2vulkan-rt`) when changing drivers: both report the same device, so its
cached pipelines would be reused.

Shader arithmetic is metal2vulkan's like-a-mac lowering (AttilaTheFun/metal2vulkan#1, on in mtlvk by default; `MTLVK_LIKE_A_MAC=0` turns it off): multiply-adds fused as Apple's compiler fuses them, `dot` as its
chain of fused multiply-adds, `mix` in Metal's form, and every narrowing to half kept.

A probe for finding which operations a workload depends on: `JUICEBOX_PERTURB=<exp2|log2|sin|cos|pow>` in mtlvk's
environment moves that function's float32 results by one ulp.

Visor's icon against a Mac VM (Xcode 27.2), 2026-12-18: the 120 px icon 924 → 54 of 14,400 pixels differing, the 1024
px icon 77,486 → 2,843 of 1,048,576 (by one, in 88 channels two). What remains is listed in rules_applejuice's
docs/known-differences.md and juicebox#136, #137.
