// gpu-precision planefit: varyfit.swift's tile25 model scored on what rprobe.swift and gprobe.swift measured: the share
// of pixels (well inside each triangle) the model gives bit for bit, and the triangles it gives entirely.
//
//   swiftc -O planefit.swift -o planefit && ./planefit <rprobe directory> <gprobe directory>
//
// The model (FINDINGS, "how a Mac interpolates a vertex output"): window positions computed in float, snapped to 1/256
// px; the plane from the third vertex with float attribute deltas; D, the doubled area in 1/256-px units, rounded to 25
// bits; R = 1/D rounded to 25 bits; gradients N·R from the exact numerators N; per 32 × 32 tile, its corner's value
// C = RN32(a0 + RN27(A·(tx − x0) + B·(ty − y0))); a pixel's value RZ(C + RN32(A)·(x − tx) + RN32(B)·(y − ty)).
// Only our own shaders' outputs are read.
import Foundation

let args = CommandLine.arguments
guard args.count == 3 else { print("usage: planefit <rprobe directory> <gprobe directory>"); exit(2) }
func rz(_ x: Double) -> Float { let f = Float(x); return abs(Double(f)) > abs(x) ? (x > 0 ? f.nextDown : f.nextUp) : f }
func rb(_ x: Double, _ bits: Int) -> Double {
    if x == 0 { return 0 }
    let e = Double(Int(floor(log2(abs(x))))), s = pow(2.0, Double(bits - 1) - e)
    return (x * s).rounded() / s
}
/// The model's value at pixel (x, y) of channel c; X, Y in 1/256 px, vertex 2 the base.
func model(_ X: [Double], _ Y: [Double], _ a: [Float], _ x: Int, _ y: Int) -> Float {
    let dx1 = X[0] - X[2], dy1 = Y[0] - Y[2], dx2 = X[1] - X[2], dy2 = Y[1] - Y[2]
    let R = rb(1 / rb(dx1 * dy2 - dx2 * dy1, 25), 25)
    let d1 = Double(a[0] - a[2]), d2 = Double(a[1] - a[2])
    let A = (d1 * dy2 - d2 * dy1) * R * 256, B = (d2 * dx1 - d1 * dx2) * R * 256
    let tx = Double(x / 32 * 32), ty = Double(y / 32 * 32), px = Double(x) + 0.5, py = Double(y) + 0.5
    let C = Float(Double(a[2]) + rb(A * (tx - X[2] / 256) + B * (ty - Y[2] / 256), 27))
    return rz(Double(C) + Double(Float(A)) * (px - tx) + Double(Float(B)) * (py - ty))
}
/// Inside the triangle by more than 4/256 px from every edge (so coverage rules don't matter).
func inside(_ X: [Double], _ Y: [Double], _ x: Int, _ y: Int) -> Bool {
    let P = ((Double(x) + 0.5) * 256, (Double(y) + 0.5) * 256)
    var signs: [Bool] = []
    for (i, j) in [(0, 1), (1, 2), (2, 0)] {
        let e = (X[j] - X[i]) * (P.1 - Y[i]) - (Y[j] - Y[i]) * (P.0 - X[i])
        if abs(e) / hypot(X[j] - X[i], Y[j] - Y[i]) <= 4 { return false }
        signs.append(e > 0)
    }
    return Set(signs).count == 1
}
var within1 = 0
func ulps(_ a: Float, _ b: Float) -> Int { abs(Int(Int64(a.bitPattern) - Int64(b.bitPattern))) }
func report(_ name: String, _ same: Int, _ total: Int, _ exact: Int, _ count: Int) {
    print("\(name): \(String(format: "%.2f", 100 * Double(same) / Double(total)))% of \(total) pixels exact, \(String(format: "%.2f", 100 * Double(within1) / Double(total)))% within 1 ulp; \(exact)/\(count) triangle channels exact")
    within1 = 0
}

// rprobe: right triangles, window positions exact; rows 256..<768, columns 256..<768 saved
do {
    let dir = args[1]
    let params = try! String(contentsOfFile: "\(dir)/rprobe.params.txt", encoding: .utf8).split(separator: "\n").map { $0.split(separator: " ").map { Double($0)! } }
    var same = 0, total = 0, exact = 0
    for (i, p) in params.enumerated() {
        let (w, h) = (p[0], p[1])
        let X = [256.0, 256 + w, 256].map { $0 * 256 }, Y = [256 + h, 256 + h, 256].map { $0 * 256 }
        let px = (try! Data(contentsOf: URL(fileURLWithPath: "\(dir)/rprobe.\(i).bin"))).withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
        for c in 0..<2 {
            let a: [Float] = c == 0 ? [0, 1, 0] : [1, 1, 0]
            var bad = 0
            for y in 256..<768 { for x in 256..<768 where inside(X, Y, x, y) {
                total += 1
                let m = model(X, Y, a, x, y), v = px[((y - 256) * 512 + x - 256) * 2 + c]
                if ulps(m, v) <= 1 { within1 += 1 }
                if m == v { same += 1 } else { bad += 1 }
            } }
            if bad == 0 { exact += 1 }
        }
    }
    report("rprobe", same, total, exact, params.count * 2)
}
// gprobe: general triangles; rows y with y mod 32 in {0, 17} saved
do {
    let dir = args[2]
    let lines = try! String(contentsOfFile: "\(dir)/gprobe.params.txt", encoding: .utf8).split(separator: "\n")
    var same = 0, total = 0, exact = 0
    for (i, l) in lines.enumerated() {
        let f = l.split(separator: " ").map { Float(bitPattern: UInt32($0, radix: 16)!) }
        // the viewport transform in float, then the snap
        let X = (0..<3).map { (Double(f[4 * $0] * 512 + 512) * 256).rounded() }
        let Y = (0..<3).map { (Double(512 - f[4 * $0 + 1] * 512) * 256).rounded() }
        let px = (try! Data(contentsOf: URL(fileURLWithPath: "\(dir)/gprobe.\(i).bin"))).withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
        for c in 0..<2 {
            let a = (0..<3).map { f[4 * $0 + 2 + c] }
            var bad = 0
            for r in 0..<64 {
                let y = r / 2 * 32 + (r % 2 == 0 ? 0 : 17)
                for x in 0..<1024 where inside(X, Y, x, y) {
                    total += 1
                    let m = model(X, Y, a, x, y), v = px[(r * 1024 + x) * 2 + c]
                    if ulps(m, v) <= 1 { within1 += 1 }
                    if m == v { same += 1 } else { bad += 1 }
                }
            }
            if bad == 0 { exact += 1 }
        }
    }
    report("gprobe", same, total, exact, lines.count * 2)
}
