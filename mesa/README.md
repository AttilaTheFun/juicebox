# lavapipe for mtlvk

mtlvk runs Metal on Vulkan; on a machine without a GPU, Vulkan is Mesa's lavapipe. One patch makes its blending round as
a Mac's GPU does (measured black-box, tools/gpu-precision/FINDINGS.md):

- `lavapipe-half-nearest-even.patch` (Mesa 26.2.4): a blended color converted to half rounds to nearest even, where
  llvmpipe rounded toward zero (its own comment: "XXX: For GL, would prefer rounding towards nearest(-even)"). A plain
  store keeps rounding toward zero, as a Mac's does. Measured on tools/gpu-precision's exact.swift: additive blending into
  RGBA16Float 41,107 → 65,536 of 65,536 values a Mac's; stores unchanged (65,536).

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

Next (metal2vulkan): source-over needs the source term and `1 − α` rounded to half in the shader too (the model in
FINDINGS.md); with this patch and them, 65,536 of 65,536.
