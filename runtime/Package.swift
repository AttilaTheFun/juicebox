// swift-tools-version: 6.2
// juicebox's runtime tools (rules_applejuice runs them on the user's own Apple files, after checking their
// sha256), on Linux or macOS, with no FUSE and no Apple tools:
//   unxip          an Xcode .xip unpacked, streamed: xar -> pbzx (xz chunks) -> cpio
//   applejuice     the runtime's commands: make-root (a root from Apple's restore image, make-root.sh's steps)
//   dscbake        the dyld cache baked for applehost
//   apfs-extract   an APFS image's volume (a restore image's system volume, sealed) written out as a directory tree
//                  with its modes, owners, times, hard links and symbolic links, compressed files decompressed
import PackageDescription

let package = Package(
    name: "juicebox-runtime",
    platforms: [.macOS(.v15)],
    products: [
        .executable(name: "unxip", targets: ["unxip"]),
        .executable(name: "apfs-extract", targets: ["apfs-extract"]),
        .executable(name: "dscbake", targets: ["dscbake"]),
        .executable(name: "applejuice", targets: ["applejuice"]),
        .executable(name: "ajrun", targets: ["ajrun"]),
    ],
    dependencies: [
        // HMAC-SHA512 for a user's password hash (make-user): CryptoKit's API on every platform
        .package(url: "https://github.com/apple/swift-crypto.git", "3.10.0"..<"5.0.0"),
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
        // the dyld cache baked for applehost (C; make-root.sh builds it too)
        .executableTarget(name: "dscbake"),
        // a container's root made from Apple's restore image, as make-root.sh makes one
        // what the boot asks of Linux that Swift reaches awkwardly (cpu_set_t, posix_spawn's flags)
        .target(name: "CHost"),
        .target(name: "RootKit", dependencies: ["ApfsKit", "XipKit", "CHost", .product(name: "Crypto", package: "swift-crypto")]),
        .testTarget(name: "RootKitTests", dependencies: ["RootKit", "CHost"]),
        .executableTarget(name: "applejuice", dependencies: ["RootKit"]),
        // an action's command run in macOS through ajd (launcher/ajd.c, compiled in macOS at boot): C, as it runs once a
        // command and starts in a millisecond
        .executableTarget(name: "ajrun"),
        // ajd's request parser (launcher/ajd_request.h, which ajd.c includes), for its tests here
        .target(name: "AJDRequest"),
        .testTarget(name: "AJDRequestTests", dependencies: ["AJDRequest"]),
    ]
)
