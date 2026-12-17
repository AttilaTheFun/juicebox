import Foundation

/// The system jobs a juicebox boot keeps from starting, as tools/harness/disabled-jobs.py writes them into a prefix
/// (both read tools/harness/disabled-jobs.json): launchd's own overrides (what `launchctl disable` writes), and a
/// LaunchDaemon that boots out the jobs launchd starts though disabled. With `remove`, both are taken out.
public struct DisabledJobs {
    struct Lists: Decodable {
        var jobs: [[String]]
        var bootout: [[String]]
        var fixed: [[String]]
    }

    let lists: Lists

    public init(json path: String) throws {
        guard let data = FileManager.default.contents(atPath: path) else { throw RootError.missing("no \(path)") }
        lists = try JSONDecoder().decode(Lists.self, from: data)
        for job in lists.jobs + lists.bootout + lists.fixed where job.count != 3 {
            throw RootError.failed("\(path): a job that isn't [domain, label, why]: \(job)")
        }
    }

    /// `over`: the root a rootless prefix overlays, whose override lists the prefix's start from (a list of the prefix
    /// hides the root's whole).
    public func apply(to prefix: String, over root: String? = nil, remove: Bool = false) throws {
        let jobs = lists.jobs + lists.bootout
        let directory = prefix + "/private/var/db/com.apple.xpc.launchd"
        try FileOps.makeDirectories(directory)
        for domain in Set((jobs + lists.fixed).map { $0[0] }).sorted() {
            let name = domain == "system" ? "disabled.plist" : "disabled.\(domain.split(separator: "/")[1]).plist"
            let path = directory + "/" + name
            let overrides = try readPlist(path) ?? root.flatMap { try? readPlist($0 + "/private/var/db/com.apple.xpc.launchd/" + name) } ?? [:]
            var wanted = overrides
            for job in lists.fixed where job[0] == domain { wanted[job[1]] = nil }
            for job in jobs where job[0] == domain { wanted[job[1]] = remove ? nil : true }
            if !NSDictionary(dictionary: wanted).isEqual(to: overrides) { try writePlist(wanted, to: path) }
        }

        // the LaunchDaemon that boots out the jobs launchd starts though disabled (gone with remove)
        let plist = prefix + "/Library/LaunchDaemons/dev.juicebox.bootout.plist"
        let script = prefix + "/private/var/db/juicebox-bootout.sh"
        if remove {
            try FileOps.remove(plist)
            try FileOps.remove(script)
            return
        }
        var lines = [
            "# (written by tools/harness/disabled-jobs.py) jobs launchd starts though disabled, booted out at boot: each tried",
            "# every 5 s for 3 minutes until it is gone (a job is only there once something has asked for it, and a gui",
            "# domain once its session is up), all at once",
        ]
        for job in lists.bootout {
            let target = "\(job[0])/\(job[1])"
            lines.append("( i=0; until /bin/launchctl bootout \(target) 2> /dev/null; do i=$((i + 5)); [ $i -ge 180 ] && break; sleep 5; done; "
                + "echo \"bootout \(target): $( [ $i -ge 180 ] && echo not done || echo done after ${i} s)\" ) &")
        }
        lines.append("wait")
        let text = lines.joined(separator: "\n") + "\n"
        if (try? String(contentsOfFile: script, encoding: .utf8)) != text { try FileOps.writeText(text, to: script, mode: 0o644) }
        let job: [String: Any] = [
            "Label": "dev.juicebox.bootout", "ProgramArguments": ["/bin/sh", "/private/var/db/juicebox-bootout.sh"],
            "RunAtLoad": true, "StandardOutPath": "/Volumes/SystemRoot/tmp/juicebox-bootout.out",
            "StandardErrorPath": "/Volumes/SystemRoot/tmp/juicebox-bootout.out",
        ]
        if let existing = try readPlist(plist), NSDictionary(dictionary: existing).isEqual(to: job) { return }
        try writePlist(job, to: plist)
    }

    private func readPlist(_ path: String) throws -> [String: Any]? {
        guard let data = FileManager.default.contents(atPath: path) else { return nil }
        return try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
    }

    private func writePlist(_ plist: [String: Any], to path: String) throws {
        let data = try plistData(plist, format: .xml)
        try FileOps.makeDirectories((path as NSString).deletingLastPathComponent)
        guard FileManager.default.createFile(atPath: path, contents: data) else { throw RootError.failed("cannot write \(path)") }
    }
}
