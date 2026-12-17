// swift-tools-version: 6.2
// juicebox's runtime tools (rules_applejuice runs them on the user's own Apple files, after checking their
// sha256), on Linux or macOS, with no FUSE and no Apple tools:
//   unxip          an Xcode .xip unpacked, streamed: xar -> pbzx (xz chunks) -> cpio
//   apfs-extract   an APFS image's volume (a restore image's system volume, sealed) written out as a directory tree
//                  with its modes, owners, times, hard links and symbolic links, compressed files decompressed
import PackageDescription

let package = Package(
    name: "juicebox-runtime",
    platforms: [.macOS(.v15)],
    products: [
        .executable(name: "unxip", targets: ["unxip"]),
        .executable(name: "apfs-extract", targets: ["apfs-extract"]),
    ],
    targets: [
        .systemLibrary(name: "CLzma", providers: [.apt(["liblzma-dev"]), .brew(["xz"])]),
        .systemLibrary(name: "CZlib", providers: [.apt(["zlib1g-dev"]), .brew(["zlib"])]),
        // Apple's LZFSE and LZVN reference decoder (BSD-3-Clause, vendored: Sources/CLzfse/README.md)
        .target(name: "CLzfse"),
        // eafer's LZBITMAP decoder (MIT, vendored: Sources/CZbitmap/README.md)
        .target(name: "CZbitmap"),
        .target(name: "XipKit", dependencies: ["CLzma", "CZlib"]),
        .executableTarget(name: "unxip", dependencies: ["XipKit"]),
        .testTarget(name: "XipKitTests", dependencies: ["XipKit", "CLzma", "CZlib"]),
        .target(name: "ApfsKit", dependencies: ["CLzfse", "CZbitmap", "CZlib"]),
        .executableTarget(name: "apfs-extract", dependencies: ["ApfsKit"]),
        .testTarget(name: "ApfsKitTests", dependencies: ["ApfsKit", "CLzfse", "CZbitmap", "CZlib"]),
    ]
)
