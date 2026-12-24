// The screen can be pictured as a CI Mac's: the session isn't locked, and `screencapture` of the whole screen and of a
// part of it both show a window that is there. ci:18 was saved with its screen locked: whole pictures were of the lock
// screen, and there were none of a part. Run a minute after a boot, once the lock's shield would be up.
//   xcrun swiftc -O -o /tmp/screen-capture tools/appkit/screen-capture.swift && /tmp/screen-capture
import AppKit

let side: CGFloat = 200
let colour = (red: 255, green: 0, blue: 255)

func picture(_ arguments: [String]) -> NSBitmapImageRep? {
    let file = FileManager.default.temporaryDirectory.appending(path: "screen-capture-\(ProcessInfo.processInfo.processIdentifier).png")
    defer { try? FileManager.default.removeItem(at: file) }
    let capture = Process()
    capture.executableURL = URL(filePath: "/usr/sbin/screencapture")
    capture.arguments = ["-x"] + arguments + [file.path]
    guard (try? capture.run()) != nil else { return nil }
    capture.waitUntilExit()
    return (try? Data(contentsOf: file)).flatMap(NSBitmapImageRep.init(data:))
}

/// Whether the picture has the window's colour at a point, in points from its top left corner.
func shows(_ picture: NSBitmapImageRep?, at point: CGPoint, of size: CGSize) -> Bool {
    guard let picture else { return false }
    let x = Int(point.x / size.width * CGFloat(picture.pixelsWide)), y = Int(point.y / size.height * CGFloat(picture.pixelsHigh))
    guard let found = picture.colorAt(x: x, y: y)?.usingColorSpace(.sRGB) else { return false }
    // (loosely: the screen's own colour space may turn it a little)
    return found.redComponent > 0.8 && found.greenComponent < 0.35 && found.blueComponent > 0.8
}

var failed = false
func say(_ what: String, _ right: Bool) {
    print("\(what): \(right ? "yes" : "NO")")
    if !right { failed = true }
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
guard let screen = NSScreen.screens.first else { print("no screen"); exit(1) }
let size = screen.frame.size
let window = NSWindow(contentRect: CGRect(x: 300, y: size.height - 300 - side, width: side, height: side),
                      styleMask: .borderless, backing: .buffered, defer: false)
window.backgroundColor = NSColor(srgbRed: CGFloat(colour.red) / 255, green: CGFloat(colour.green) / 255, blue: CGFloat(colour.blue) / 255, alpha: 1)
window.orderFrontRegardless()
app.activate()
RunLoop.main.run(until: Date(timeIntervalSinceNow: 3))

let session = CGSessionCopyCurrentDictionary() as? [String: Any]
say("a desktop session", session != nil)
say("the session is unlocked", (session?["CGSSessionScreenIsLocked"] as? Int ?? 0) == 0)
let middle = CGPoint(x: 300 + side / 2, y: 300 + side / 2)
say("the whole screen's picture shows the window", shows(picture([]), at: middle, of: size))
say("a part's picture shows the window", shows(picture(["-R300,300,\(Int(side)),\(Int(side))"]), at: CGPoint(x: side / 2, y: side / 2), of: CGSize(width: side, height: side)))
exit(failed ? 1 : 0)
