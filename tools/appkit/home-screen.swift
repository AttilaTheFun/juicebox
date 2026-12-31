// Whether the picture of a new iPhone 17 Pro simulator's Home Screen shows its icons and widgets, and not what stands in for them.
// A Home Screen at rest isn't enough: with the GPU's results lost on the way, iOS put its blank icon for every app and left the
// Maps widget black, and stayed like that.
//
//   swiftc -O -o home-screen home-screen.swift && ./home-screen [--draw] picture.png
//
// --draw also draws the two widgets in characters, dark to light, for a log that can't hold a picture.
//
// Every icon is looked at: once only the last two, Siri and Settings, were missing. What stands in for an icon is either gray lines
// on white or a glass that the wallpaper shows through: neither has strong colors or black, and the glass is part gray where the
// wallpaper is. Exit status 0 when all are there.
import CoreGraphics
import Foundation
import ImageIO

let draws = CommandLine.arguments.dropFirst().first == "--draw"
guard CommandLine.arguments.count == (draws ? 3 : 2),
    let source = CGImageSourceCreateWithURL(URL(fileURLWithPath: CommandLine.arguments.last!) as CFURL, nil),
    let picture = CGImageSourceCreateImageAtIndex(source, 0, nil)
else {
    print("usage: home-screen [--draw] picture.png")
    exit(2)
}
// (460 x 1000 is near enough the screen's shape, and makes a place in it easy to read)
let width = 460, height = 1000
let context = CGContext(
    data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
    bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
context.interpolationQuality = .medium
context.draw(picture, in: CGRect(x: 0, y: 0, width: width, height: height))
let bytes = context.data!.assumingMemoryBound(to: UInt8.self)

/// The share of the square's pixels, in percent, that `counts` says yes to: it gets the smallest and the largest of red, green and blue.
func share(_ x: Int, _ y: Int, _ half: Int, where counts: (_ smallest: Int, _ largest: Int) -> Bool) -> Double {
    var number = 0
    for row in (y - half)...(y + half) {
        for column in (x - half)...(x + half) {
            let at = (row * width + column) * 4, color = [Int(bytes[at]), Int(bytes[at + 1]), Int(bytes[at + 2])]
            if counts(color.min()!, color.max()!) { number += 1 }
        }
    }
    return 100 * Double(number) / Double((2 * half + 1) * (2 * half + 1))
}

var wrong = false
func check(_ name: String, _ found: Double, atLeast wanted: Double) {
    print(found >= wanted ? "ok   " : "WRONG", name, String(format: "%.1f%%, at least %.1f%%", found, wanted))
    if found < wanted { wrong = true }
}
for (name, x, y) in [("Photos", 177, 369), ("Maps", 283, 369), ("News", 389, 369), ("Health", 71, 484), ("Wallet", 177, 484), ("Safari", 180, 921), ("Messages", 280, 921)] {
    check("the icon of \(name) is in color:", share(x, y, 30) { $1 - $0 > 120 }, atLeast: 5)
}
for (name, x, y) in [("Calendar", 71, 369), ("Siri", 283, 484)] {
    check("the icon of \(name) has black in it:", share(x, y, 30) { $1 < 60 }, atLeast: 5)
}
check("the icon of Settings is gray:", share(389, 484, 30) { $1 - $0 < 14 && (71..<215).contains($1) }, atLeast: 60)
// (without a network the widget draws the squared paper that maps lie on: light, a little yellow. Blank it's white, and with the GPU's
// results lost black)
let map = share(124, 197, 80) { $1 - $0 > 60 }, paper = share(124, 197, 80) { $0 > 215 && (5..<25).contains($1 - $0) }
if map >= 50 { check("the Maps widget shows a map:", map, atLeast: 50) } else { check("the Maps widget shows a map, or its squared paper:", paper, atLeast: 85) }
check("the Calendar widget is a white page,", share(336, 197, 80) { low, _ in low > 250 }, atLeast: 60)
check("... with something written on it:", share(336, 197, 80) { $1 < 100 }, atLeast: 0.5)
if draws {
    // (each character stands for 4 x 8 pixels, by their mean: a letter of the widget's text is about one character)
    let shades = Array("@%#*+=-:. ")
    for y in stride(from: 106, to: 290, by: 8) {
        var line = ""
        for x in stride(from: 32, to: 428, by: 4) {
            var sum = 0
            for row in y..<(y + 8) { for column in x..<(x + 4) { for color in 0..<3 { sum += Int(bytes[(row * width + column) * 4 + color]) } } }
            line.append(shades[min(sum * shades.count / (8 * 4 * 3 * 256), shades.count - 1)])
        }
        print("|\(line)|")
    }
}
exit(wrong ? 1 : 0)
