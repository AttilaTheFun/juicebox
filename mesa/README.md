# lavapipe for mtlvk

mtlvk runs Metal on Vulkan; on a machine without a GPU, Vulkan is Mesa's lavapipe. One patch makes its blending, filtering and some math round
as a Mac's GPU does (measured black-box, tools/gpu-precision/FINDINGS.md):

- `lavapipe-like-metal.patch` (Mesa 26.2.4), measured on tools/gpu-precision's exact.swift against a Mac VM:
  - a blended color converted to half rounds to nearest even, where llvmpipe rounded toward zero (its own comment:
    "XXX: For GL, would prefer rounding towards nearest(-even)"); a plain store keeps rounding toward zero, as a Mac's;
  - a blend into a 16-bit float attachment takes a Mac's form: each factor and the source term rounded to half, the
    destination term not; the sum rounded to half;
  - a blend into an 8-bit unorm RGBA or BGRA attachment does the same in half precision, through llvmpipe's float
    blend path (the sRGB formats'), the destination read as the half nearest its code and the result written as the
    code nearest it (one- and two-channel 8-bit formats not yet: juicebox#136);
  - linear filtering, every weight rounded half up to 1/256 after the coordinate is clamped to the edge texels'
    centres: a float texture's exact weighted sum rounded once to f32, ties away from zero; a 16-bit float texture's
    products each truncated to a multiple of 2^(E - 17) (E the largest of the terms' texel-plus-weight exponents),
    their sum rounded to half, ties away; an 8-bit unorm texture's sum in bytes rounded half up to 1/16 of a byte
    (llvmpipe's 8-bit AoS sampling is off for these);
  - float32 reciprocal, reciprocal square root, division and square root from tables of a Mac's own outputs for every
    mantissa (`lp_bld_apple_math.c`; tables from tools/gpu-precision's sweep.swift on a Mac: `rcp.b0.bin`,
    `rsqrt.b0.bin`, `rsqrt.b1.bin`, 32 MB each, in `$JUICEBOX_APPLE_MATH_DIR`): measured a function of the mantissa (and
    the exponent's parity), `a / b = a · rcp(b)`, `sqrt(x) = x · rsqrt(x)`; 100% of 8M inputs per binade a Mac's. The
    tables are a Mac GPU's outputs: keep them private like Apple's other files (not in this repository, juicebox's
    runtime or any cache). They are optional: without them (the variable unset, or a table missing or not 32 MB)
    these four are llvmpipe's own, never a failure, and lavapipe says which on stderr once (`juicebox lavapipe: …`).
    Compiled code reads the tables at fixed addresses, so llvmpipe's disk cache keys on whether they are loaded (and
    on `JUICEBOX_PERTURB`): a shader compiled with them is never read back by a process without them.

  - on aarch64, a conversion to half that rounds to nearest even (no rounding given, or rtne) is the CPU's own
    (`fptrunc`: FCVT under the default FPCR), its NaNs made the canonical `0x7E00` with their sign as NIR's lowering
    made them, where llvmpipe had NIR lower every one (`nir_lower_fp16_casts`) to an if/else of integer operations.
    The same bits (Visor's 16 Icon Composer images byte for byte either way), but shaders holding thousands of
    conversions (metal2vulkan's like-a-mac lowering keeps every narrowing to half) went from 596,000 LLVM instructions
    and 13.7 s to compile to 163,000 and 0.27 s; a cold desktop login with like-a-mac from 52.5 s to 8.4 s (6.9 s without).

  Every case above now matches a Mac in all of the measured values (tools/gpu-precision: exact.swift, sample8.swift,
  half1d/half2d/r16f2d.swift); before the patch, for example, 32,668–41,107 of 65,536 blended RGBA16Float values did.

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

Shader arithmetic is metal2vulkan's like-a-mac lowering (AttilaTheFun/metal2vulkan#1, switched on in mtlvk by
`MTLVK_LIKE_A_MAC=1`, which rules_applejuice's `applejuice up` sets; a desktop boot leaves it off: WindowServer's first
login on lavapipe took 45 s with it rather than 1 s): multiply-adds fused as Apple's compiler fuses them, `dot` as its
chain of fused multiply-adds, `mix` in Metal's form, and every narrowing to half kept.

A probe for finding which operations a workload depends on: `JUICEBOX_PERTURB=<exp2|log2|sin|cos|pow>` in mtlvk's
environment moves that function's float32 results by one ulp.

Visor's icon against a Mac VM (Xcode 27.2), 2026-12-18: the 120 px icon 924 → 54 of 14,400 pixels differing, the 1024
px icon 77,486 → 2,843 of 1,048,576 (by one, in 88 channels two). What remains is listed in rules_applejuice's
docs/known-differences.md and juicebox#136, #137.
