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
| Blend into RGBA16Float, `one + one` | sum rounded to nearest even (65,536/65,536) | sum rounded toward zero (65,536/65,536) |
| Blend into RGBA16Float, source over, straight and premultiplied | `RTE16( d·RTE16(1−αs) + RTE16(s·Fs) )`, the destination product unrounded (65,536/65,536 each) | computed in fp32, rounded toward zero (65,536/65,536) |
| Linear sampling of RGBA16Float | weights rounded to 8 fractional bits, result rounded to half (65,224/65,536) | full-precision weights, fp32 result |
| half `fma`, `mix`, `exp`; float `a*b+c`, `fma`, `mix` | differ (model not fitted yet) | |

Next: in-shader blending for half-float attachments with the Mac's rounding (metal2vulkan already blends in the
shader for some formats: `extended_blend`, `rotated_blend`), filtering with 8-bit weights for half textures, then the
arithmetic and sRGB models, and actool's icon again.
