// overlay-marks <upper> <lower>[:<lower>...]: makes an overlay's upper folder fit to be a read-only layer of other overlays,
// in a user namespace too (as root, with nothing mounted over the folder). Prints what it changed; exits 1 if something is left.
//
// An upper folder holds more than files: marks, in attributes, that mean something only together with what lies below.
//   metacopy   only the owner or mode was changed: the file here has no contents, they are the lower one's
//   redirect   a folder was renamed: its name below is another
//   opaque     a folder made anew: the one below with its name isn't seen
// An overlay in a user namespace reads its own marks only, as user.*, and doesn't take the first two at all: such a file would
// be empty and such a folder would lack what is below. So those files and folders get their contents here, and an
// opaque folder gets its mark in both forms. (What is deleted is a character device 0/0, which every overlay knows.)
//
// One redirect stays: a simulator runtime's Contents, whose folder is new and which points at its own path below. That is
// 18 GB of Apple's files, and a box mounts them there itself (tools/ci/juicebox-ci, box_mounts).
import Glibc

// (Linux' own calls, which Swift's Glibc module leaves out)
@_silgen_name("unshare") func unshare(_ flags: Int32) -> Int32
@_silgen_name("llistxattr") func llistxattr(_ path: UnsafePointer<CChar>, _ names: UnsafeMutablePointer<CChar>?, _ size: Int) -> Int
@_silgen_name("lgetxattr") func lgetxattr(_ path: UnsafePointer<CChar>, _ name: UnsafePointer<CChar>, _ value: UnsafeMutableRawPointer?, _ size: Int) -> Int
@_silgen_name("lsetxattr") func lsetxattr(_ path: UnsafePointer<CChar>, _ name: UnsafePointer<CChar>, _ value: UnsafeRawPointer, _ size: Int, _ flags: Int32) -> Int32
let CLONE_NEWNS: Int32 = 0x20000

func fail(_ what: String) -> Never {
	fputs("overlay-marks: \(what): \(String(cString: strerror(errno)))\n", stderr)
	exit(2)
}

func attributes(_ path: String) -> [String] {
	let size = llistxattr(path, nil, 0)
	guard size > 0 else { return [] }
	var names = [CChar](repeating: 0, count: size)
	let got = llistxattr(path, &names, size)
	guard got > 0 else { return [] }
	return names[..<got].split(separator: 0).map { String(decoding: $0.map { UInt8(bitPattern: $0) }, as: UTF8.self) }
}

func value(_ path: String, _ name: String) -> [UInt8] {
	var bytes = [UInt8](repeating: 0, count: 4096)
	let size = lgetxattr(path, name, &bytes, bytes.count)
	return size < 0 ? [] : Array(bytes[..<size])
}

/// The paths of a folder and what is in it with each of the marks, folders before their contents.
struct Marks {
	var metacopy: [String] = [], redirect: [String] = [], opaque: [String] = [], runtimes: [String] = []
	private let top: String

	init(in folder: String) { top = folder; look(at: folder, folder: true) }

	private mutating func look(at path: String, folder: Bool) {
		for name in attributes(path) {
			switch name {
			case "trusted.overlay.metacopy": metacopy.append(path)
			case "trusted.overlay.redirect" where folder:
				let same = value(path, name) == Array(path.utf8.dropFirst(top.utf8.count))
				if same && path.hasSuffix(".simruntime/Contents") { runtimes.append(path) } else { redirect.append(path) }
			case "trusted.overlay.opaque" where value(path, name) == Array("y".utf8): opaque.append(path)
			default: break
			}
		}
		guard folder else { return }
		guard let entries = opendir(path) else { fail(path) }
		while let entry = readdir(entries) {
			let name = withUnsafePointer(to: &entry.pointee.d_name) { $0.withMemoryRebound(to: CChar.self, capacity: 256) { String(cString: $0) } }
			if name == "." || name == ".." { continue }
			look(at: path + "/" + name, folder: entry.pointee.d_type == UInt8(DT_DIR))
		}
		closedir(entries)
	}
}

func run(_ program: String, _ arguments: [String]) {
	var pid: pid_t = 0
	var argv: [UnsafeMutablePointer<CChar>?] = ([program] + arguments).map { strdup($0) } + [nil]
	let started = posix_spawn(&pid, program, nil, nil, &argv, environ)
	guard started == 0 else { errno = started; fail(program) }
	var status: Int32 = 0
	waitpid(pid, &status, 0)
	guard status == 0 else { errno = EIO; fail("\(program) \(arguments.joined(separator: " "))") }
}

guard CommandLine.arguments.count == 3, geteuid() == 0 else {
	fputs("usage (as root): overlay-marks <upper folder> <lower folder>[:<lower folder>...]\n", stderr)
	exit(2)
}
var upper = CommandLine.arguments[1]
while upper.count > 1 && upper.hasSuffix("/") { upper.removeLast() }
let lower = CommandLine.arguments[2]
let before = Marks(in: upper)

if !before.metacopy.isEmpty || !before.redirect.isEmpty {
	// the overlay as macOS had it, in mounts of this process alone; the work folder has to be on the upper one's disk
	guard unshare(CLONE_NEWNS) == 0, mount(nil, "/", nil, UInt(MS_REC) | UInt(MS_PRIVATE), nil) == 0 else { fail("mounts of its own") }
	let work = upper + ".marks-work", merged = upper + ".marks-merged"
	for folder in [work, merged] { guard mkdir(folder, 0o700) == 0 else { fail(folder) } }
	defer { _ = umount2(merged, 0); run("/bin/rm", ["-rf", work]); rmdir(merged) }
	let options = "lowerdir=\(lower),upperdir=\(upper),workdir=\(work),index=off,metacopy=on,redirect_dir=on"
	guard mount("overlay", merged, "overlay", 0, options) == 0 else { fail("the overlay (\(options))") }

	for path in before.metacopy {
		// (a file opened to be written gets its contents first. Its times stay: they came with the change of its owner)
		let seen = merged + path.dropFirst(upper.count)
		let file = open(seen, O_WRONLY | O_NOFOLLOW | O_CLOEXEC)
		guard file >= 0 else { fail(seen) }
		close(file)
	}
	for path in before.redirect {
		let seen = merged + path.dropFirst(upper.count)
		guard access(seen, F_OK) == 0 else { continue }  // (it was in a folder that has been copied already)
		guard attributes(path).contains("trusted.overlay.redirect") else { continue }
		run("/bin/cp", ["-a", "--", seen, seen + ".marks-copy"])
		run("/bin/rm", ["-rf", "--", seen])
		guard rename(seen + ".marks-copy", seen) == 0 else { fail(seen) }
	}
	sync()
}

var after = Marks(in: upper)
for path in after.opaque where value(path, "user.overlay.opaque") != Array("y".utf8) {
	guard lsetxattr(path, "user.overlay.opaque", "y", 1, 0) == 0 else { fail(path) }
}
print("\(before.metacopy.count) files and \(before.redirect.count) folders got their contents; \(after.opaque.count) folders hide the ones below, \(after.runtimes.count) runtimes are left to be mounted")
for path in after.metacopy + after.redirect { print("left: \(path)") }
exit(after.metacopy.isEmpty && after.redirect.isEmpty ? 0 : 1)
