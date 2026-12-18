import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// juicebox's runtime as one relocatable directory (rules_applejuice's `applejuice_runtime`, from juicebox's release):
/// Darling, built with a placeholder prefix, plus juicebox's programs, mtlvk with lavapipe, and every Linux library they
/// load, glibc and its loader among them, so that it runs in any arm64 Linux container. Only open-source code: Darling's
/// and the libraries' (Ubuntu's packages, Mesa, LLVM); never a file of Apple's software, and never the Mac GPU's rcp/rsqrt
/// tables (mesa/README.md).
///
/// Layout (the placeholder prefix is the bundle's root):
///   bin/                 darling, darlingserver, mtlvk, applejuice, unxip, ajrun, dscbake, ipsw; ajd's sources; the jobs
///   libexec/darling/     Darling's installed tree (mldr, applehost, iokitd, its libraries)
///   lib/                 the Linux programs' libraries: Ubuntu's, with glibc and its loader (every program's interpreter)
///   lib/mldr/            mldr's: Ubuntu noble's glibc (2.39: under 2.43 Apple's programs crashed, tools/image/build-ci.sh)
///                        and the native libraries Darling's processes load (iokitd's X11)
///   share/vulkan/icd.d/  lavapipe's manifest (its library by a relative path), which the boot hands mtlvk
///   licenses/            each component's license and where its source is (NOTICE.md)
///   relocate.json        the placeholder, and the files and links that hold it
///
/// The placeholder is a long fixed path; `relocate` rewrites it in place to wherever the bundle was unpacked, made up to
/// the same length by a directory in the bundle (`<bundle>/___…`) that its contents move into (a link to each left at
/// the top), so no file changes size and Darling's tree has a real, canonical path.
public enum RuntimeBundle {
    public struct Manifest: Codable {
        public var placeholder: String
        /// files (relative) holding the placeholder's bytes
        public var files: [String]
        /// symbolic links (relative) whose targets hold it
        public var links: [String]
    }

    /// The bundle at `directory` made to work there: the placeholder rewritten to its own path. Run by its own loader,
    /// as nothing in it runs before this (`lib/ld-linux-aarch64.so.1 --library-path lib bin/applejuice relocate .`).
    /// Done once: a second run finds nothing to rewrite.
    public static func relocate(_ directory: String) throws {
        guard let real = realpath(directory, nil) else { throw RootError.system("realpath \(directory)", errno) }
        let here = String(cString: real)
        free(real)
        guard let data = FileManager.default.contents(atPath: here + "/relocate.json") else {
            throw RootError.missing("\(here)/relocate.json: not a juicebox runtime bundle")
        }
        let manifest = try JSONDecoder().decode(Manifest.self, from: data)
        let placeholder = Array(manifest.placeholder.utf8)
        // The same length: the bundle's path, then (when shorter) a link in it to itself named to make up the
        // difference, so that every rewritten path is an ordinary one. (Padding with slashes instead gave Darling's
        // tree a path with repeated slashes, which dyld refused as DYLD_ROOT_PATH: iokitd found none of its libraries.)
        var replacement = Array(here.utf8)
        let missing = placeholder.count - replacement.count
        if missing < 0 || missing == 1 || missing > 256 {
            throw RootError.failed("the bundle's path is \(replacement.count) bytes; its placeholder \(placeholder.count): unpack it at a path of at most \(placeholder.count - 2) bytes (and over \(placeholder.count - 257))")
        }
        if missing > 1 {
            // the bundle's contents moved into a directory of that name, a link to each left where it was: Darling's
            // tree is then reached by its real, canonical path (dyld took neither a link nor repeated slashes in it)
            let name = String(repeating: "_", count: missing - 1)
            let inner = here + "/" + name
            var st = stat()
            if lstat(inner, &st) != 0 {
                guard mkdir(inner, 0o755) == 0 else { throw RootError.system("mkdir \(inner)", errno) }
                for entry in try FileManager.default.contentsOfDirectory(atPath: here) where entry != name && entry != "relocate.json" {
                    try FileOps.move(here + "/" + entry, to: inner + "/" + entry)
                    try FileOps.makeSymlink(name + "/" + entry, at: here + "/" + entry)
                }
            }
            replacement += Array(("/" + name).utf8)
        }
        // (the prefix as Darling now has it compiled in, for the boot: iokitd's job names Darling's tree by this same
        // string, which dyld takes as DYLD_ROOT_PATH only when it is the one darlingserver gives)
        try FileOps.writeText(String(decoding: replacement, as: UTF8.self) + "\n", to: String(decoding: replacement, as: UTF8.self) + "/relocated-prefix", mode: 0o644)
        var rewritten = 0
        let root = String(decoding: replacement, as: UTF8.self)
        for relative in manifest.files {
            let path = root + "/" + relative
            guard var bytes = FileManager.default.contents(atPath: path).map({ [UInt8]($0) }) else {
                throw RootError.missing("\(path): listed in relocate.json, not in the bundle")
            }
            if replace(&bytes, placeholder, with: replacement) == 0 { continue }
            // (in place: the file keeps its inode, mode and size)
            let fd = open(path, O_WRONLY | O_CLOEXEC)
            guard fd >= 0 else { throw RootError.system("open \(path)", errno) }
            defer { close(fd) }
            let written = bytes.withUnsafeBytes { pwrite(fd, $0.baseAddress, $0.count, 0) }
            guard written == bytes.count else { throw RootError.system("write \(path)", errno) }
            rewritten += 1
        }
        for relative in manifest.links {
            let path = root + "/" + relative
            let target = try FileManager.default.destinationOfSymbolicLink(atPath: path)
            var bytes = Array(target.utf8)
            if replace(&bytes, placeholder, with: replacement) == 0 { continue }
            try FileOps.makeSymlink(String(decoding: bytes, as: UTF8.self), at: path)
            rewritten += 1
        }
        print("runtime relocated to \(here) (\(rewritten) files and links)")
    }

    /// Every occurrence of `needle` in `bytes` replaced by `replacement` (the same length); the count.
    static func replace(_ bytes: inout [UInt8], _ needle: [UInt8], with replacement: [UInt8]) -> Int {
        precondition(needle.count == replacement.count && !needle.isEmpty)
        var count = 0, i = 0
        let first = needle[0], n = needle.count
        while i + n <= bytes.count {
            if bytes[i] == first && bytes[i..<i + n].elementsEqual(needle) {
                bytes.replaceSubrange(i..<i + n, with: replacement)
                count += 1
                i += n
            } else {
                i += 1
            }
        }
        return count
    }

    /// What `make` gathers, on the machine that built them (arm64 Ubuntu, as root).
    public struct Inputs {
        /// Darling installed with `-DCMAKE_INSTALL_PREFIX=<prefix>` (a long placeholder: the bundle is made there)
        public var prefix: String
        /// juicebox's runtime programs (swift build -c release --static-swift-stdlib), ipsw, and ajd's sources and the jobs
        public var tools: [String]
        public var mtlvk: String
        /// Mesa built with mesa/lavapipe-like-metal.patch (its prefix: lib/libvulkan_lvp.so) and its source (its license)
        public var mesa: String
        public var mesaSource: String
        /// Ubuntu noble's ld-linux-aarch64.so.1, libc.so.6 and libm.so.6, for mldr
        public var mldrGlibc: String
        /// licenses that no package records: name -> file (Darling's, juicebox's, metal2vulkan's, ipsw's)
        public var licenses: [String: String]
        /// mtlvk's Cargo.toml: its crates' licenses (cargo metadata)
        public var mtlvkManifest: String
        public init(prefix: String, tools: [String], mtlvk: String, mesa: String, mesaSource: String, mldrGlibc: String,
                    licenses: [String: String], mtlvkManifest: String) {
            self.prefix = prefix; self.tools = tools; self.mtlvk = mtlvk; self.mesa = mesa; self.mesaSource = mesaSource
            self.mldrGlibc = mldrGlibc; self.licenses = licenses; self.mtlvkManifest = mtlvkManifest
        }
    }

    static let glibcNames: Set<String> = ["ld-linux-aarch64.so.1", "libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1", "libresolv.so.2", "libutil.so.1"]

    /// The bundle made in `inputs.prefix` (Darling's tree is there already), its manifest written last.
    public static func make(_ inputs: Inputs, log: (String) -> Void = { print($0) }) throws {
        let p = inputs.prefix
        for directory in ["bin", "lib/mldr", "share/vulkan/icd.d", "licenses/packages"] { try FileOps.makeDirectories(p + "/" + directory) }
        for tool in inputs.tools + [inputs.mtlvk] {
            try FileOps.copyFile(tool, to: p + "/bin/" + (tool as NSString).lastPathComponent)
        }

        // lavapipe and the Vulkan loader, beside the programs' libraries
        var mesaLibrary = inputs.mesa + "/lib/libvulkan_lvp.so"
        if !FileManager.default.fileExists(atPath: mesaLibrary) {
            mesaLibrary = try FileOps.find(inputs.mesa, suffix: "/libvulkan_lvp.so").first ?? mesaLibrary
        }
        try FileOps.copyFile(mesaLibrary, to: p + "/lib/libvulkan_lvp.so")
        // (relative to the manifest, as the Vulkan loader takes it)
        try FileOps.writeText("""
            {"file_format_version": "1.0.1", "ICD": {"library_path": "../../../lib/libvulkan_lvp.so", "api_version": "1.4.335", "library_arch": "64", "is_portability_driver": false}}

            """, to: p + "/share/vulkan/icd.d/lvp_icd.json", mode: 0o644)

        // The Linux programs: their libraries (ldd's closure) into lib/, their interpreter and search path there
        let mldr = p + "/libexec/darling/usr/libexec/darling/mldr"
        var programs = ["darling", "darlingserver", "darling-coredump", "mtlvk"].map { p + "/bin/" + $0 }
        programs += inputs.tools.map { p + "/bin/" + ($0 as NSString).lastPathComponent }
        programs = programs.filter { isDynamicELF($0) }
        var copied: [String: String] = [:]  // bundle path -> where it came from
        for program in programs + [p + "/lib/libvulkan_lvp.so"] {
            for (name, source) in try libraries(of: program, prefix: p) where copied[p + "/lib/" + name] == nil {
                try FileOps.copyFile(source, to: p + "/lib/" + name)
                copied[p + "/lib/" + name] = source
            }
        }
        // (the loader, which ash loads by name)
        if copied[p + "/lib/libvulkan.so.1"] == nil, let loader = try systemLibrary("libvulkan.so.1") {
            try FileOps.copyFile(loader, to: p + "/lib/libvulkan.so.1")
            copied[p + "/lib/libvulkan.so.1"] = loader
            for (name, source) in try libraries(of: loader, prefix: p) where copied[p + "/lib/" + name] == nil {
                try FileOps.copyFile(source, to: p + "/lib/" + name)
                copied[p + "/lib/" + name] = source
            }
        }
        for program in programs {
            try patchelf(["--set-interpreter", p + "/lib/ld-linux-aarch64.so.1", "--force-rpath", "--set-rpath", p + "/lib", program], log: log)
        }
        for (library, _) in copied where !glibcNames.contains((library as NSString).lastPathComponent) {
            try patchelf(["--force-rpath", "--set-rpath", p + "/lib", library], log: log)
        }

        // mldr: noble's glibc, and the native libraries Darling's processes load (each ELF library in Darling's tree,
        // and what they need), found in lib/mldr first (DT_RPATH, which dlopen from them follows too)
        for name in ["ld-linux-aarch64.so.1", "libc.so.6", "libm.so.6"] {
            try FileOps.copyFile(inputs.mldrGlibc + "/" + name, to: p + "/lib/mldr/" + name)
        }
        var native: [String: String] = [:]
        for library in try elfFiles(below: p + "/libexec/darling") where library != mldr {
            for (name, source) in try libraries(of: library, prefix: p) where !glibcNames.contains(name) && native[name] == nil {
                try FileOps.copyFile(source, to: p + "/lib/mldr/" + name)
                native[name] = source
            }
        }
        for (_, source) in native { copied[p + "/lib/mldr/" + (source as NSString).lastPathComponent] = source }
        try patchelf(["--set-interpreter", p + "/lib/mldr/ld-linux-aarch64.so.1", "--force-rpath", "--set-rpath", p + "/lib/mldr", mldr], log: log)
        for name in native.keys { try patchelf(["--force-rpath", "--set-rpath", p + "/lib/mldr", p + "/lib/mldr/" + name], log: log) }

        try writeLicenses(inputs, copied: Array(copied.values), log: log)

        // the manifest, last: every file and link holding the placeholder
        let placeholder = Array(p.utf8)
        var files: [String] = [], links: [String] = []
        guard let walker = FileManager.default.enumerator(atPath: p) else { throw RootError.missing(p) }
        while let relative = walker.nextObject() as? String {
            let path = p + "/" + relative
            var st = stat()
            guard lstat(path, &st) == 0 else { continue }
            if st.st_mode & S_IFMT == S_IFLNK {
                if let target = try? FileManager.default.destinationOfSymbolicLink(atPath: path), target.contains(p) { links.append(relative) }
            } else if st.st_mode & S_IFMT == S_IFREG, let data = FileManager.default.contents(atPath: path) {
                var bytes = [UInt8](data)
                if replace(&bytes, placeholder, with: placeholder) > 0 { files.append(relative) }
            }
        }
        let manifest = Manifest(placeholder: p, files: files.sorted(), links: links.sorted())
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        try FileOps.writeData(try encoder.encode(manifest), to: p + "/relocate.json", mode: 0o644)
        log("bundle in \(p): \(programs.count) programs, \(copied.count) libraries, \(files.count) files and \(links.count) links to relocate")
    }

    /// A dynamically linked ELF file (an executable or a library)
    static func isDynamicELF(_ path: String) -> Bool {
        guard let handle = FileHandle(forReadingAtPath: path) else { return false }
        defer { try? handle.close() }
        let head = [UInt8](handle.readData(ofLength: 4))
        guard head == [0x7f, 0x45, 0x4c, 0x46] else { return false }
        return (try? capture("/usr/bin/ldd", [path]))?.contains("=>") ?? false
    }

    static func elfFiles(below directory: String) throws -> [String] {
        guard let walker = FileManager.default.enumerator(atPath: directory) else { return [] }
        var found: [String] = []
        while let relative = walker.nextObject() as? String {
            let path = directory + "/" + relative
            var st = stat()
            guard lstat(path, &st) == 0, st.st_mode & S_IFMT == S_IFREG else { continue }
            if isDynamicELF(path) { found.append(path) }
        }
        return found.sorted()
    }

    /// ldd's closure of a program or library: name -> the file (links followed)
    static func libraries(of path: String, prefix: String) throws -> [(String, String)] {
        let output = try capture("/usr/bin/ldd", [path])
        var found: [(String, String)] = []
        for line in output.split(separator: "\n") {
            // (ldd indents each line with a tab)
            let fields = line.split(whereSeparator: { $0 == " " || $0 == "\t" })
            // "libx.so.1 => /usr/lib/.../libx.so.1 (0x...)", or the loader: "/lib/ld-linux-aarch64.so.1 (0x...)"
            var source: String?
            if fields.count >= 3, fields[1] == "=>", fields[2].hasPrefix("/") { source = String(fields[2]) }
            else if fields.count >= 1, fields[0].hasPrefix("/") { source = String(fields[0]) }
            if line.contains("not found") { throw RootError.missing("\(path): \(line.trimmingCharacters(in: .whitespaces))") }
            guard var source else { continue }
            let name = (source as NSString).lastPathComponent
            // (a bundle made again over its prefix: what an earlier run copied there is found there; take the system's)
            if source.hasPrefix(prefix + "/") {
                guard let system = name == "ld-linux-aarch64.so.1" ? "/lib/ld-linux-aarch64.so.1" : try systemLibrary(name) else {
                    throw RootError.missing("\(name): only in the bundle, not on this machine")
                }
                source = system
            }
            guard let real = realpath(source, nil) else { continue }
            let file = String(cString: real)
            free(real)
            found.append((name, file))
        }
        return found
    }

    static func systemLibrary(_ name: String) throws -> String? {
        for line in try capture("/sbin/ldconfig", ["-p"]).split(separator: "\n") where line.trimmingCharacters(in: .whitespaces).hasPrefix(name + " ") {
            if let path = line.split(separator: " ").last { return String(path) }
        }
        return nil
    }

    static func patchelf(_ arguments: [String], log: (String) -> Void) throws {
        _ = try capture("/usr/bin/patchelf", arguments)
    }

    /// A program's standard output; an error if it fails.
    static func capture(_ program: String, _ arguments: [String]) throws -> String {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: program)
        process.arguments = arguments
        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = FileHandle(forWritingAtPath: "/dev/null")
        try process.run()
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        guard process.terminationReason == .exit, process.terminationStatus == 0 else {
            throw RootError.failed("\(program) \(arguments.joined(separator: " ")) failed (\(process.terminationStatus))")
        }
        return String(decoding: data, as: UTF8.self)
    }

    /// licenses/: each Ubuntu package a library came from (its copyright file, its version, its source package and
    /// where that source is: Launchpad keeps every version's), Mesa's, and the ones given; NOTICE.md lists them all.
    static func writeLicenses(_ inputs: Inputs, copied: [String], log: (String) -> Void) throws {
        let l = inputs.prefix + "/licenses"
        var packages: [String: (version: String, source: String)] = [:]
        for file in Set(copied) {
            guard let owner = try? capture("/usr/bin/dpkg", ["-S", file]), let name = owner.split(separator: ":").first.map(String.init) else {
                throw RootError.missing("\(file): no Ubuntu package owns it, so its license isn't known")
            }
            guard packages[name] == nil else { continue }
            // (a line each: a package installed for more than one architecture, libc6 and zlib1g among them, has an
            // entry for each, all of one version; the first is taken)
            let entry = try capture("/usr/bin/dpkg-query", ["-W", "-f", "${Version}\t${source:Package}\n", name])
                .split(separator: "\n").first.map(String.init) ?? ""
            let fields = entry.split(separator: "\t").map(String.init)
            packages[name] = (fields.first ?? "", fields.count > 1 ? fields[1] : name)
            try FileOps.copyFile("/usr/share/doc/\(name)/copyright", to: "\(l)/packages/\(name).copyright")
        }
        for (name, file) in inputs.licenses { try FileOps.copyFile(file, to: "\(l)/\(name)") }
        try FileOps.copyFile(inputs.mesaSource + "/docs/license.rst", to: "\(l)/mesa.license.rst")
        // mtlvk's crates, from Cargo's own record of them (the lock file's versions)
        let cargo = ProcessInfo.processInfo.environment["CARGO"] ?? (NSHomeDirectory() + "/.cargo/bin/cargo")
        let metadata = try capture(cargo, ["metadata", "--format-version", "1", "--locked", "--manifest-path", inputs.mtlvkManifest])
        guard let json = try JSONSerialization.jsonObject(with: Data(metadata.utf8)) as? [String: Any],
              let crates = json["packages"] as? [[String: Any]] else { throw RootError.failed("cargo metadata: no packages") }
        var table = "crate\tversion\tlicense\tsource\n"
        for crate in crates.sorted(by: { ($0["name"] as? String ?? "") < ($1["name"] as? String ?? "") }) {
            let source = (crate["source"] as? String) ?? (crate["repository"] as? String) ?? "juicebox"
            table += "\(crate["name"] as? String ?? "")\t\(crate["version"] as? String ?? "")\t\(crate["license"] as? String ?? "(see the crate)")\t\(source)\n"
        }
        try FileOps.writeText(table, to: "\(l)/mtlvk-crates.tsv", mode: 0o644)

        var notice = """
            # juicebox's runtime: what is in it, its licenses, and its sources

            Open-source code only: no file of Apple's software, and not the Mac GPU's measured rcp/rsqrt tables (lavapipe
            works without them; juicebox's mesa/README.md).

            - **juicebox** (Darling's additions, applehost, the runtime's programs, mtlvk): GPL-3.0-or-later,
              https://github.com/AttilaTheFun/juicebox (`juicebox.LICENSE`).
            - **Darling** (bin/darling, darlingserver, libexec/darling): GPL-3.0, with Apple's open-source components under
              their own licenses (APSL-2.0 and others, in each component's source), https://github.com/AttilaTheFun/darling
              at the commit juicebox's build-darling.sh pins (`darling.LICENSE`).
            - **metal2vulkan** (in mtlvk): https://github.com/AttilaTheFun/metal2vulkan at the commit mtlvk/Cargo.toml pins
              (`metal2vulkan.LICENSE`); mtlvk's other Rust crates are listed with their licenses in `mtlvk-crates.tsv`.
            - **Mesa** (lib/libvulkan_lvp.so: lavapipe) 26.2.4 with juicebox's mesa/lavapipe-like-metal.patch: MIT
              (`mesa.license.rst`), https://archive.mesa3d.org/mesa-26.2.4.tar.xz and the patch in juicebox.
            - **ipsw** (bin/ipsw): MIT, https://github.com/blacktop/ipsw (`ipsw.LICENSE`).
            - **glibc**: LGPL-2.1-or-later. lib/'s is Ubuntu's (below, package libc6); lib/mldr/'s is Ubuntu 24.04 (noble)'s,
              version \(nobleGlibcVersion(inputs.mldrGlibc) ?? "2.39"), source https://launchpad.net/ubuntu/+source/glibc.
              As the LGPL asks, their complete source is at those addresses, and on request from the juicebox project.

            ## Ubuntu's packages (lib/, lib/mldr/)

            Each package's copyright file is `packages/<package>.copyright`; its source is the source package at that
            version on Launchpad (https://launchpad.net/ubuntu/+source/<source>/<version>).

            | package | version | source |
            |---|---|---|

            """
        for (name, info) in packages.sorted(by: { $0.key < $1.key }) {
            notice += "| \(name) | \(info.version) | https://launchpad.net/ubuntu/+source/\(info.source)/\(info.version) |\n"
        }
        try FileOps.writeText(notice, to: "\(l)/NOTICE.md", mode: 0o644)
        log("licenses: \(packages.count) packages")
    }

    /// Ubuntu's version string inside a libc.so.6 ("GNU C Library (Ubuntu GLIBC 2.39-0ubuntu8.6) ...")
    static func nobleGlibcVersion(_ directory: String) -> String? {
        guard let data = FileManager.default.contents(atPath: directory + "/libc.so.6") else { return nil }
        let text = String(decoding: data, as: UTF8.self)
        guard let range = text.range(of: "Ubuntu GLIBC ") else { return nil }
        return String(text[range.upperBound...].prefix { $0 != ")" })
    }
}
