import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// An Xcode-shaped directory of forwarders (rules_applejuice's toolchains): for every executable below Xcode's
/// Contents/Developer, a link at the same path below `<out>/Contents/Developer` to `ajrun`, which, called by that path,
/// runs Xcode's own tool in macOS. Directories with no executable are left out; plain files (an SDK's headers, say) are
/// not copied: the tools read them in macOS.
public enum Forwarders {
    public static func make(developer: String, into out: String, ajrun: String) throws -> Int {
        let root = out + "/Contents/Developer"
        try FileOps.makeDirectories(root)
        guard let walker = FileManager.default.enumerator(atPath: developer) else { throw RootError.missing(developer) }
        var made = 0
        while let relative = walker.nextObject() as? String {
            // (not into bundles and SDKs, whose executables no build runs by path: frameworks' binaries, an SDK's
            // usr/bin is the target's)
            if relative.hasSuffix(".framework") || relative.hasSuffix(".sdk") || relative.hasSuffix(".app") || relative.hasSuffix(".bundle") {
                walker.skipDescendants()
                continue
            }
            let path = developer + "/" + relative
            var st = stat()
            guard stat(path, &st) == 0, st.st_mode & S_IFMT == S_IFREG, st.st_mode & 0o111 != 0 else { continue }
            let link = root + "/" + relative
            try FileOps.makeDirectories((link as NSString).deletingLastPathComponent)
            try FileOps.makeSymlink(ajrun, at: link)
            made += 1
        }
        return made
    }
}
