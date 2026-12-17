// Generated from make-root.sh's heredocs (the launchd jobs juicebox adds to a root): keep the two the same.
// Darling's installed tree is /Volumes/SystemRoot + `darling` (make-root.sh: /usr/local/libexec/darling).

enum RootJobs {
    static func all(darling: String) -> [(path: String, contents: String)] {
        [
            ("System/Library/LaunchDaemons/dev.agent-sim.iokitd.plist", """
                <?xml version="1.0" encoding="UTF-8"?>
                <!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
                <plist version="1.0">
                <dict>
                	<key>Label</key>
                	<string>dev.agent-sim.iokitd</string>
                	<key>ProgramArguments</key>
                	<array>
                		<string>/Volumes/SystemRoot\(darling)/usr/sbin/iokitd</string>
                	</array>
                	<key>EnvironmentVariables</key>
                	<dict>
                		<key>DYLD_ROOT_PATH</key>
                		<string>/Volumes/SystemRoot\(darling)</string>
                		<key>IOKITD_MTLVK_SOCKET</key>
                		<string>/Volumes/SystemRoot/tmp/macos-mtlvk.sock</string>
                		<key>IOKITD_STAND_INS</key>
                		<string>IOTimeSyncDaemonService,IOTimeSyncClockManager,IOTimeSyncgPTPManager</string>
                	</dict>
                	<key>RunAtLoad</key>
                	<true/>
                	<key>KeepAlive</key>
                	<true/>
                	<key>StandardErrorPath</key>
                	<string>/Volumes/SystemRoot/tmp/iokitd.err</string>
                </dict>
                </plist>
                """ + "\n"),
            ("System/Library/LaunchDaemons/dev.agent-sim.run.plist", """
                <?xml version="1.0" encoding="UTF-8"?>
                <!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
                <plist version="1.0">
                <dict>
                	<key>Label</key>
                	<string>dev.agent-sim.run</string>
                	<key>ProgramArguments</key>
                	<array>
                		<string>/bin/sh</string>
                		<string>/private/var/db/agent-sim-run.sh</string>
                	</array>
                	<key>RunAtLoad</key>
                	<true/>
                	<key>StandardOutPath</key>
                	<string>/Volumes/SystemRoot/tmp/agent-sim-run.out</string>
                	<key>StandardErrorPath</key>
                	<string>/Volumes/SystemRoot/tmp/agent-sim-run.out</string>
                </dict>
                </plist>
                """ + "\n"),
            ("System/Library/LaunchDaemons/dev.agent-sim.network.plist", """
                <?xml version="1.0" encoding="UTF-8"?>
                <!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
                <plist version="1.0">
                <dict>
                	<key>Label</key>
                	<string>dev.agent-sim.network</string>
                	<key>ProgramArguments</key>
                	<array>
                		<string>/bin/sh</string>
                		<string>/private/var/db/agent-sim-network.sh</string>
                	</array>
                	<key>RunAtLoad</key>
                	<true/>
                </dict>
                </plist>
                """ + "\n"),
        ]
    }
}
