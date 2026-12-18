# lavapipe for mtlvk

mtlvk runs Metal on Vulkan; on a machine without a GPU, Vulkan is Mesa's lavapipe. One patch makes its blending round as
a Mac's GPU does (measured black-box, tools/gpu-precision/FINDINGS.md):

- `lavapipe-like-metal.patch` (Mesa 26.2.4), measured on tools/gpu-precision's exact.swift against a Mac VM:
  - a blended color converted to half rounds to nearest even, where llvmpipe rounded toward zero (its own comment:
    "XXX: For GL, would prefer rounding towards nearest(-even)"); a plain store keeps rounding toward zero, as a Mac's;
  - a blend into a 16-bit float attachment takes a Mac's form: each factor and the source term rounded to half, the
    destination term not (llvmpipe's lerp for complementary factors otherwise);
  - a float texture's linear weights rounded to 1/256, and a 16-bit float texture's filtered value rounded to half.

  - float32 reciprocal, reciprocal square root, division and square root from tables of a Mac's own outputs for every
    mantissa (`lp_bld_apple_math.c`; tables from tools/gpu-precision's sweep.swift on a Mac: `rcp.b0.bin`,
    `rsqrt.b0.bin`, `rsqrt.b1.bin`, 32 MB each, in `$JUICEBOX_APPLE_MATH_DIR`): measured a function of the mantissa (and
    the exponent's parity), `a / b = a · rcp(b)`, `sqrt(x) = x · rsqrt(x)`; 100% of 8M inputs per binade a Mac's. The
    tables are a Mac GPU's outputs: keep them private like Apple's other files (not in this repository).

  Blending into RGBA16Float (add, straight and premultiplied source-over, multiply): 32,668–41,107 → 65,536 of 65,536
  values a Mac's; stores unchanged (65,536). Linear sampling of RGBA32Float: 20 → 55,111 exact, all 65,536 within 1e-6;
  of RGBA16Float, into a half or a float: 7 and 35,654 → 65,223.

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

Shader arithmetic is metal2vulkan's (AttilaTheFun/metal2vulkan branch like-a-mac: mix, half fma, float contraction).
Still different from a Mac (FINDINGS.md): half arithmetic's fusing, blending into BGRA8Unorm, sRGB encoding. Visor's icon: 1024 px renders 77,486 → 45,650 of
1,048,576 pixels differing; the 120 px icon 924 → 571.
