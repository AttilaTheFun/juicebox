// gpu-precision varyfit: models of how a GPU interpolates a vertex output, scored against what varying.swift measured
// (its quad, a 4-vertex triangle strip, w = 1, the float2 `uv` written to RGBA32Float).
//
//   swiftc -O varyfit.swift -o varyfit && ./varyfit <varying.swift directory> [model ...]
//
// For each model and channel: the share of covered pixels whose value is the measured one bit for bit, and the largest
// difference in units in the last place. A model: how the vertices' window positions snap (`exact`, or to 1/2^k of a
// pixel, rounded to nearest), and how the value is interpolated at the pixel's centre:
//   lerp64      the exact barycentric combination, rounded once to float;
//   bary32      barycentrics in float, then b0·a0 + b1·a1 + b2·a2 in float;
//   base32      a0 + b1·(a1 − a0) + b2·(a2 − a0) in float, fused;
//   persp32     the perspective path at w = 1: 1/w and a/w interpolated in float, then divided;
//   fixed       barycentrics from integer edge functions on the snapped positions (exact), the value in float.
// Only our own shader's outputs are read.
import Foundation

let args = CommandLine.arguments
guard args.count >= 2 else { print("usage: varyfit <directory> [model ...]"); exit(2) }
let W = 1056, H = 1216
let q: [Float] = [-0.98765, -0.97531, 0.96543, 0.95321, 12.3456, 7.891, 1043.21, 1200.87]  // varying.swift's quad
let measured: [Float] = {
    let d = try! Data(contentsOf: URL(fileURLWithPath: args[1]).appendingPathComponent("varying.out_uv.bin"))
    return d.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
}()

struct Vertex { var x: Double; var y: Double; var a: [Float] }
/// The quad's vertices as the vertex function computes them (`mix` in float) and the viewport maps them.
func vertices() -> [Vertex] {
    (0..<4).map { i in
        let c: [Float] = [Float(i & 1), Float(i >> 1)]
        let p = (0..<2).map { k in q[k] + (q[k + 2] - q[k]) * c[k] }
        let a = (0..<2).map { k in q[4 + k] + (q[6 + k] - q[4 + k]) * c[k] }
        return Vertex(x: (Double(p[0]) + 1) / 2 * Double(W), y: (1 - Double(p[1])) / 2 * Double(H), a: a)
    }
}
func snapped(_ v: Double, _ bits: Int?) -> Double {
    guard let bits else { return v }
    let s = Double(1 << bits)
    return (v * s).rounded(.toNearestOrEven) / s
}

/// The value of channel `c` at pixel centre (px, py) in triangle `t`, by `model`; nil outside it.
func interpolate(_ t: [Vertex], _ px: Double, _ py: Double, _ c: Int, _ model: String) -> Float? {
    let (x0, y0, x1, y1, x2, y2) = (t[0].x, t[0].y, t[1].x, t[1].y, t[2].x, t[2].y)
    let den = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    let b1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / den
    let b2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / den
    let b0 = 1 - b1 - b2
    guard b0 >= -1e-9, b1 >= -1e-9, b2 >= -1e-9 else { return nil }
    let (a0, a1, a2) = (t[0].a[c], t[1].a[c], t[2].a[c])
    switch model {
    case "lerp64":
        return Float(b0 * Double(a0) + b1 * Double(a1) + b2 * Double(a2))
    case "bary32":
        let (f0, f1, f2) = (Float(b0), Float(b1), Float(b2))
        return f0 * a0 + f1 * a1 + f2 * a2
    case "base32":
        let (f1, f2) = (Float(b1), Float(b2))
        return a0.addingProduct(f1, a1 - a0).addingProduct(f2, a2 - a0)
    case "persp32":
        // 1/w = 1 at each vertex; a/w = a: both interpolated in float, then divided
        let (f0, f1, f2) = (Float(b0), Float(b1), Float(b2))
        let inv = f0 + f1 + f2
        let num = f0 * a0 + f1 * a1 + f2 * a2
        return num / inv
    case "fixed":
        // edge functions on positions in 1/256 pixel units: exact integers; barycentrics their ratio, in float
        let s = 256.0
        let X = [x0, x1, x2].map { ($0 * s).rounded() }, Y = [y0, y1, y2].map { ($0 * s).rounded() }
        let PX = px * s, PY = py * s
        let e1 = (PX - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (PY - Y[0])
        let e2 = (X[1] - X[0]) * (PY - Y[0]) - (PX - X[0]) * (Y[1] - Y[0])
        let area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0])
        let f1 = Float(e1) / Float(area), f2 = Float(e2) / Float(area)
        return (a0.addingProduct(f1, a1 - a0)).addingProduct(f2, a2 - a0)
    default:
        fatalError("model \(model)")
    }
}

let models = args.count > 2 ? Array(args.dropFirst(2)) : ["lerp64", "bary32", "base32", "persp32", "fixed"]
let snaps: [Int?] = [nil, 8]
for model in models {
    for bits in snaps {
        let v = vertices().map { Vertex(x: snapped($0.x, bits), y: snapped($0.y, bits), a: $0.a) }
        let triangles = [[v[0], v[1], v[2]], [v[1], v[3], v[2]]]
        var same = [0, 0], worst = [0, 0], covered = 0
        for y in 0..<H {
            for x in 0..<W {
                let i = (y * W + x) * 4
                guard measured[i] != 0 || measured[i + 1] != 0 else { continue }
                let (px, py) = (Double(x) + 0.5, Double(y) + 0.5)
                guard let t = triangles.first(where: { interpolate($0, px, py, 0, "lerp64") != nil }) else { continue }
                covered += 1
                for c in 0..<2 {
                    guard let got = interpolate(t, px, py, c, model) else { continue }
                    let d = abs(Int64(got.bitPattern) - Int64(measured[i + c].bitPattern))
                    if d == 0 { same[c] += 1 }
                    worst[c] = max(worst[c], Int(d))
                }
            }
        }
        let snap = bits.map { "1/\(1 << $0)" } ?? "exact"
        let name = model.padding(toLength: 8, withPad: " ", startingAt: 0) + " snap " + snap.padding(toLength: 6, withPad: " ", startingAt: 0)
        print(name + String(format: " u: %6.2f%% exact, max %d ulps | v: %6.2f%% exact, max %d ulps",
                            100 * Double(same[0]) / Double(covered), worst[0], 100 * Double(same[1]) / Double(covered), worst[1]))
    }
}
