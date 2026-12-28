// The ways a shadow or a blur is drawn, in one window, beside what a real Mac draws. The window server blurs most of them
// itself (a compute pass of 32 x 32 threads); where that was refused, those shadows were missing (docs/burndown.md, S44).
//
//   swiftc -O -o window-shadows window-shadows.swift && ./window-shadows [picture.png]
//
// Each cell's gray levels (their mean, and its darkest) against a Mac VM's of the same picture, macOS 27.0.1, a screen at
// 1x. Exits with 1 when a cell differs. (For new numbers: --print, on a Mac.)
import AppKit
import SwiftUI

struct Cell<V: View>: View {
    let name: String
    @ViewBuilder let view: V
    var body: some View { VStack(spacing: 6) { view.frame(width: 90, height: 50); Text(name).font(.system(size: 9)) } }
}
struct Shadows: View {
    var symbol: some View { Image(systemName: "play.circle.fill").font(.title).foregroundColor(.white) }
    var body: some View {
        VStack(spacing: 14) {
            HStack {
                Cell(name: "symbol r2") { symbol.shadow(radius: 2) }
                Cell(name: "symbol none") { symbol }
                Cell(name: "symbol r2 black") { symbol.shadow(color: .black, radius: 2) }
                Cell(name: "symbol r6 black") { symbol.shadow(color: .black, radius: 6) }
                Cell(name: "symbol r0 y3") { symbol.shadow(color: .black, radius: 0, y: 3) }
            }
            HStack {
                Cell(name: "text r2") { Text("Play").font(.title).foregroundColor(.white).shadow(radius: 2) }
                Cell(name: "circle r2") { Circle().fill(.white).frame(width: 24).shadow(radius: 2) }
                Cell(name: "rect r6 black") { Rectangle().fill(.white).frame(width: 40, height: 24).shadow(color: .black, radius: 6) }
                Cell(name: "group r2") { symbol.compositingGroup().shadow(color: .black, radius: 2) }
                Cell(name: "drawing r2") { symbol.shadow(color: .black, radius: 2).padding(8).drawingGroup() }
            }
            HStack {
                Cell(name: "blur r2") { symbol.foregroundColor(.black).blur(radius: 2) }
                Cell(name: "bordered") { Button("OK") {}.buttonStyle(.bordered) }
                Cell(name: "NSShadow layer") { LayerShadow() }
                Cell(name: "layer, path") { LayerShadow(path: true) }
                Cell(name: "image r2") { Image(nsImage: NSImage(systemSymbolName: "play.circle.fill", accessibilityDescription: nil)!).shadow(color: .black, radius: 2) }
            }
        }
        .padding(16).background(Color(white: 0.92))
    }
}
struct LayerShadow: NSViewRepresentable {
    var path = false
    func makeNSView(context: Context) -> NSView {
        let v = NSView(frame: NSRect(x: 0, y: 0, width: 90, height: 50)); v.wantsLayer = true
        let l = CALayer(); l.frame = CGRect(x: 25, y: 13, width: 40, height: 24); l.backgroundColor = .white
        l.shadowColor = .black; l.shadowOpacity = 1; l.shadowRadius = 4; l.shadowOffset = .zero
        if path { l.shadowPath = CGPath(rect: l.bounds, transform: nil) }
        v.layer!.addSublayer(l); return v
    }
    func updateNSView(_ v: NSView, context: Context) {}
}
let app = NSApplication.shared
app.setActivationPolicy(.regular)
let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 520, height: 290), styleMask: [.titled], backing: .buffered, defer: false)
window.contentView = NSHostingView(rootView: Shadows())
window.appearance = NSAppearance(named: .aqua)
window.setFrameTopLeftPoint(NSPoint(x: 100, y: 1000)); window.makeKeyAndOrderFront(nil); app.activate(ignoringOtherApps: true)

/// Each cell's mean and darkest gray level on a Mac VM, in reading order.
let names = ["symbol r2", "symbol none", "symbol r2 black", "symbol r6 black", "symbol r0 y3",
             "text r2", "circle r2", "rect r6 black", "group r2", "drawing r2",
             "blur r2", "bordered", "NSShadow layer", "layer, path", "image r2"]
let mac: [(mean: Double, darkest: Int)] = [
    (235.19, 184),
    (236.49, 235),
    (232.60, 80),
    (227.64, 81),
    (231.90, 0),
    (233.77, 187),
    (235.99, 206),
    (224.69, 125),
    (232.60, 80),
    (232.58, 80),
    (236.48, 235),
    (228.50, 33),
    (229.89, 129),
    (229.29, 129),
    (227.51, 12),
]
let print1 = CommandLine.arguments.contains("--print")
let picture = CommandLine.arguments.dropFirst().first { !$0.hasPrefix("-") } ?? NSTemporaryDirectory() + "window-shadows.png"

func cells(_ path: String) -> [(mean: Double, darkest: Int)]? {
    guard let source = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil),
          let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else { print("no picture at \(path)"); return nil }
    let width = image.width, height = image.height
    guard width == 514, height == 293 else { print("the picture is \(width) x \(height), not 514 x 293 (a screen at 1x?)"); return nil }
    var bytes = [UInt8](repeating: 0, count: width * height * 4)
    // (drawn in the picture's own color space: its values as they are)
    let context = CGContext(data: &bytes, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
                            space: image.colorSpace!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    context.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
    return (0..<15).map { cell in
        let left = 16 + cell % 5 * 98, top = 48 + cell / 5 * 81
        var sum = 0, darkest = 765
        for y in top..<top + 50 { for x in left..<left + 90 {
            let p = (y * width + x) * 4, level = Int(bytes[p]) + Int(bytes[p + 1]) + Int(bytes[p + 2])
            sum += level; darkest = min(darkest, level)
        } }
        return (Double(sum) / 3 / 4500, darkest / 3)
    }
}
/// The window server's idea of the window: its size, once it is on the screen.
@MainActor func shown() -> CGSize? {
    guard let listed = CGWindowListCopyWindowInfo([.optionIncludingWindow], CGWindowID(window.windowNumber)) as? [[String: Any]],
          let it = listed.first, it[kCGWindowIsOnscreen as String] as? Bool == true,
          let bounds = it[kCGWindowBounds as String] as? NSDictionary else { return nil }
    return CGRect(dictionaryRepresentation: bounds)?.size
}
/// The picture is taken once the window has the size its cells give it, the window server shows it at that size, and both
/// have stayed so for 3 s; after 40 s, as it is. (A Mac: after 0.3 s. juicebox's first program with a window after a boot:
/// 3 to 7 s, and the window server has it 2 points too high, or not on the screen yet, for a second or two of them.)
let began = Date()
var settled: Date?
Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { timer in
    MainActor.assumeIsolated {
        let now = Date()
        if window.contentView!.frame.height == 290 || shown() != window.frame.size { settled = nil } else if settled == nil { settled = now }
        guard settled.map({ now.timeIntervalSince($0) >= 3 }) ?? (now.timeIntervalSince(began) >= 40) else { return }
        timer.invalidate()
        print(settled.map { String(format: "settled after %.1f s", $0.timeIntervalSince(began)) } ?? "not settled after 40 s")
        take()
    }
}
@MainActor func take() {
    // (juicebox's first capture after a boot takes 7 to 16 s, and gave no picture in 1 of 23 boots: asked again, and said so)
    var seen: [(mean: Double, darkest: Int)]?
    for attempt in 1...3 where seen == nil {
        let p = Process(); p.executableURL = URL(fileURLWithPath: "/usr/sbin/screencapture")
        p.arguments = ["-x", "-o", "-l\(window.windowNumber)", picture]; try? p.run(); p.waitUntilExit()
        if p.terminationStatus == 0 { seen = cells(picture) }
        if seen == nil { print("capture \(attempt): no picture (screencapture's status \(p.terminationStatus))"); Thread.sleep(forTimeInterval: 1) }
    }
    guard let seen else { print("window-shadows: no picture: WRONG"); exit(1) }
    if print1 { for c in seen { print(String(format: "    (%.2f, %d),", c.mean, c.darkest)) }; exit(0) }
    var wrong = 0
    for (i, c) in seen.enumerated() {
        // A shadow left out moves its cell's mean by 1.3 levels or more (measured with the blur refused).
        let ok = abs(c.mean - mac[i].mean) <= 0.1 && abs(c.darkest - mac[i].darkest) <= 3
        if !ok { wrong += 1; print(String(format: "%@: mean %.2f, darkest %d; a Mac's %.2f, %d", names[i], c.mean, c.darkest, mac[i].mean, mac[i].darkest)) }
    }
    print(wrong == 0 ? "window-shadows: 15 cells as a Mac's: right" : "window-shadows: \(wrong) of 15 cells differ: WRONG")
    exit(wrong == 0 ? 0 : 1)
}
app.run()
