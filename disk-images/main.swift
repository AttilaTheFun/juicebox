// The volumes of attached disk images, for macOS' mount(): a program of Linux' that boot.sh starts beside macOS.
//
//   disk-images <socket>             waits there. mount("hfs") in Darling's emulation hands it an open /dev/fuse and a disk's open
//                                    blocks, and makes the mount when it hears that the volume is good
//   disk-images --volume <name>      one volume, a process of its own that is the blocks' owner's: file 3 is /dev/fuse, 4 the
//                                    connection to whoever mounts it, 5 the blocks
//   disk-images --list <blocks>      what is in a volume, for a look and for the tests
//
// A question on the socket: a disk's name (32 bytes, "disk4s1", for the log), with the two open files. The answer: 4 bytes, 0 or Linux'
// number of an error. Then one byte when it is mounted; without it the volume is given up. Anybody may ask: they get a process that
// may do no more than the owner of the file they had open already, and that reads this file only.

import Glibc

func say(_ text: String) {
    let line = Array("disk-images: \(text)\n".utf8)
    _ = write(2, line, line.count)
}

func fail(_ text: String) -> Never {
    say(text)
    exit(1)
}

func open(volume path: String) throws -> HFSVolume {
    let file = open(path, O_RDONLY | O_CLOEXEC)
    var about = stat()
    guard file >= 0, fstat(file, &about) == 0 else { throw Damaged(what: "\(path) can't be opened") }
    return try HFSVolume(file: file, size: UInt64(about.st_size))
}

func serve(_ name: String) -> Never {
    func answer(_ error: Int32) { withUnsafeBytes(of: error) { _ = write(4, $0.baseAddress!, 4) } }
    // (a stranger's file is read from here on: as nobody who may do more than its owner)
    var about = stat()
    guard fstat(5, &about) == 0, about.st_mode & S_IFMT == S_IFREG else {
        answer(ENXIO)
        fail("\(name): these are no disk's blocks")
    }
    guard setgroups(0, nil) == 0, setgid(about.st_gid == 0 ? 65534 : about.st_gid) == 0, setuid(about.st_uid == 0 ? 65534 : about.st_uid) == 0 else {
        answer(EPERM)
        fail("can't become user \(about.st_uid)")
    }
    // (a small image can be made to say very much: what is too large ends this process, or takes too long to look through, and the mount
    // fails with it)
    var most = rlimit(rlim_cur: 2 << 30, rlim_max: 2 << 30)
    setrlimit(__rlimit_resource_t(RLIMIT_AS.rawValue), &most)
    alarm(60)
    let server: VolumeServer
    do {
        server = VolumeServer(try HFSVolume(file: 5, size: UInt64(about.st_size)), fuse: 3, owner: about.st_uid, group: about.st_gid)
    } catch {
        answer(EINVAL)
        fail("\(name): \(error)")
    }
    alarm(0)
    answer(0)
    var mounted: UInt8 = 0
    guard read(4, &mounted, 1) == 1 else { exit(0) }
    close(4)
    for _ in 0..<3 {
        var thread = pthread_t()
        pthread_create(&thread, nil, { server in
            Unmanaged<VolumeServer>.fromOpaque(server!).takeUnretainedValue().run()
            return nil
        }, Unmanaged.passRetained(server).toOpaque())
    }
    server.run()
    exit(0)
}

/// One question, answered by a process of its own
func handle(_ connection: Int32) {
    defer { close(connection) }
    // (one that says nothing keeps the others waiting no longer than this)
    var patience = timeval(tv_sec: 2, tv_usec: 0)
    setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &patience, socklen_t(MemoryLayout<timeval>.size))
    var question = [UInt8](repeating: 0, count: 32), control = [UInt8](repeating: 0, count: 64)
    let (length, files): (Int, [Int32]) = question.withUnsafeMutableBytes { bytes in
        control.withUnsafeMutableBytes { control in
            var part = iovec(iov_base: bytes.baseAddress, iov_len: bytes.count), message = msghdr()
            return withUnsafeMutablePointer(to: &part) { part in
                message.msg_iov = part
                message.msg_iovlen = 1
                message.msg_control = control.baseAddress
                message.msg_controllen = control.count
                let length = recvmsg(connection, &message, Int32(MSG_CMSG_CLOEXEC))
                // (descriptors: a header of 16 bytes says so, its length, level SOL_SOCKET, type SCM_RIGHTS)
                guard length > 0, message.msg_controllen >= 16, case let end = control.load(as: Int.self), end <= control.count, control.load(fromByteOffset: 8, as: Int32.self) == SOL_SOCKET,
                    control.load(fromByteOffset: 12, as: Int32.self) == 1
                else { return (length, []) }
                return (length, stride(from: 16, to: end, by: 4).map { control.load(fromByteOffset: $0, as: Int32.self) })
            }
        }
    }
    defer { for file in files { close(file) } }
    let name = question.name(at: 0) ?? "", numbers = name.dropFirst(4).split(separator: "s", maxSplits: 1, omittingEmptySubsequences: false)
    guard length == 32, files.count == 2, name.hasPrefix("disk"), name.utf8.count < 32, numbers.allSatisfy({ !$0.isEmpty && $0.utf8.allSatisfy { (0x30...0x39).contains($0) } }) else {
        say("a question that isn't understood")
        return
    }
    var actions = posix_spawn_file_actions_t(), attributes = posix_spawnattr_t()
    posix_spawn_file_actions_init(&actions)
    posix_spawnattr_init(&attributes)
    defer {
        posix_spawn_file_actions_destroy(&actions)
        posix_spawnattr_destroy(&attributes)
    }
    // (first out of the way of 3 to 5)
    let high = [files[0], connection, files[1]].map { fcntl($0, F_DUPFD_CLOEXEC, 10) }
    defer { for file in high { close(file) } }
    for (index, file) in high.enumerated() { posix_spawn_file_actions_adddup2(&actions, file, Int32(3 + index)) }
    let words = ["disk-images", "--volume", name]
    var arguments: [UnsafeMutablePointer<CChar>?] = words.map { strdup($0) } + [nil]
    defer { for argument in arguments { free(argument) } }
    var process = pid_t()
    let error = posix_spawn(&process, "/proc/self/exe", &actions, &attributes, &arguments, environ)
    if error != 0 { say("no process for \(name): \(String(cString: strerror(error)))") }
}

func list(_ path: String) {
    do {
        let volume = try open(volume: path)
        print("volume \"\(volume.name)\", \(volume.totalBlocks) blocks of \(volume.blockSize)")
        func walk(_ folder: UInt32, _ path: String) throws {
            for entry in volume.folders[folder]?.entries.sorted(by: { $0.name < $1.name }) ?? [] {
                guard let node = volume.nodes[entry.id] else { continue }
                var sum: UInt32 = 0, at: UInt64 = 0
                while true {
                    let bytes = try volume.read(node.data, at: at, 1 << 20)
                    if bytes.isEmpty { break }
                    for byte in bytes { sum = (sum ^ UInt32(byte)) &* 16_777_619 }
                    at += UInt64(bytes.count)
                }
                let attributes = (volume.attributes[entry.id] ?? [:]).keys.sorted().joined(separator: ",")
                print("\(path)\(entry.name)\t\(String(node.mode, radix: 8))\t\(node.data.size)\t\(String(sum, radix: 16))\t\(node.resource.size)\t\(attributes)")
                if node.isFolder { try walk(entry.id, "\(path)\(entry.name)/") }
            }
        }
        try walk(HFSVolume.root, "")
    } catch { fail("\(path): \(error)") }
}

let arguments = CommandLine.arguments
switch arguments.count {
case 3 where arguments[1] == "--volume": serve(arguments[2])
case 3 where arguments[1] == "--list": list(arguments[2])
case 2 where arguments[1].hasPrefix("/"):
    signal(SIGCHLD, SIG_IGN)
    signal(SIGPIPE, SIG_IGN)
    var address = sockaddr_un()
    address.sun_family = sa_family_t(AF_UNIX)
    let path = Array(arguments[1].utf8)
    guard path.count < 100 else { fail("the socket's path is too long") }
    withUnsafeMutableBytes(of: &address.sun_path) { $0.copyBytes(from: path) }
    unlink(arguments[1])
    let waiting = socket(AF_UNIX, Int32(SOCK_SEQPACKET.rawValue) | Int32(SOCK_CLOEXEC.rawValue), 0)
    let bound = withUnsafePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(waiting, $0, socklen_t(MemoryLayout<sockaddr_un>.size)) } }
    guard waiting >= 0, bound == 0, chmod(arguments[1], 0o666) == 0, listen(waiting, 16) == 0 else { fail("no socket at \(arguments[1]): \(String(cString: strerror(errno)))") }
    while true {
        let connection = accept(waiting, nil, nil)
        guard connection >= 0 else { continue }
        _ = fcntl(connection, F_SETFD, FD_CLOEXEC)
        handle(connection)
    }
default: fail("usage: disk-images <socket> | --volume <name> | --list <blocks>")
}
