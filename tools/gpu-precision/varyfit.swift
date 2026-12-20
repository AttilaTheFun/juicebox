// gpu-precision varyfit: models of how a GPU interpolates a vertex output, scored against what varying.swift measured
// (its cases: quads drawn as 4-vertex triangle strips and single triangles, w = 1, the float2 `uv` written to
// RGBA32Float).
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
//   fixed       barycentrics from integer edge functions on the snapped positions (exact), the value in float;
//   plane32     a plane per triangle, value = A·x + B·y + C with A, B, C rounded to float, fused from the origin;
//   plane32v0   the same relative to the triangle's first vertex: a0 + A·(x − x0) + B·(y − y0), fused;
//   tile32      FINDINGS' model: the plane from the third vertex with float deltas; per 32 × 32 tile, its corner's value
//               rounded to nearest, then C + A·(x − tx) + B·(y − ty) (A, B as float) rounded toward zero;
//   tile25      tile32 with the setup FINDINGS found later: positions in 1/256 px, the doubled area D rounded to 25
//               bits, R = 1/D rounded to 25 bits, gradients N·R from the exact numerators N; the tile's corner value
//               RN32(a0 + RN27(A·(tx − x0) + B·(ty − y0))); the steps RN32(A), RN32(B).
// Only our own shader's outputs are read.
import Foundation

let args = CommandLine.arguments
guard args.count >= 2 else { print("usage: varyfit <directory> [model ...]"); exit(2) }
let W = 1056, H = 1216
// varying.swift's cases
let cases: [(String, String, [Float])] = [
    ("quad", "quad", [-0.98765, -0.97531, 0.96543, 0.95321, 12.3456, 7.891, 1043.21, 1200.87]),
    ("unit", "quad", [-0.98765, -0.97531, 0.96543, 0.95321, 0.0, 0.0, 1.0, 1.0]),
    ("reversed", "quad", [-0.98765, -0.97531, 0.96543, 0.95321, 1043.21, 1200.87, 12.3456, 7.891]),
    ("offset", "quad", [-0.98765, -0.97531, 0.96543, 0.95321, 5012.3456, 4007.891, 6043.21, 5200.87]),
    ("small", "quad", [-0.31234, -0.20987, 0.27654, 0.33321, 3.25, 1.5, 515.75, 401.125]),
    ("tri_a", "triangle", [-0.9123, -0.8456, 10.5, 20.25, 0.8765, -0.6123, 900.75, 50.5, -0.1234, 0.9345, 300.125, 1100.0]),
    ("tri_b", "triangle", [0.95, 0.9, 0.0, 0.0, -0.95, 0.31, 1.0, 0.25, 0.12, -0.97, 0.5, 1.0]),
    ("p2", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.0, 0.0, 512.0, 512.0]),
    ("p2_frac", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.1, 0.3, 512.1, 512.3]),
    ("p2_shift", "quad1024", [-0.5 + 1.0 / 131072, -0.5 + 3.0 / 131072, 0.5 + 1.0 / 131072, 0.5 + 3.0 / 131072, 0.0, 0.0, 512.0, 512.0]),
    ("p2_unit", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.0, 0.0, 1.0, 1.0]),
    ("p2_d", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.0, 0.0, 512.1, 512.1]),
    ("p2_d2", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.0, 0.0, 500.3, 300.7]),
    ("g500", "quad1024", [-0.5, -0.5, 0.4765625, 0.5, 0.0, 0.0, 1.0, 1.0]),
    ("g300", "quad1024", [-0.5, -0.25, 0.0859375, 0.5, 0.0, 0.0, 1.0, 1.0]),
    ("g300o", "quad1024", [-0.5, -0.25, 0.0859375, 0.5, 0.3, 0.7, 1.3, 1.7]),
]
func measured(_ name: String) -> [Float]? {
    guard let d = try? Data(contentsOf: URL(fileURLWithPath: args[1]).appendingPathComponent("varying.\(name).out_uv.bin")) else { return nil }
    return d.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
}

struct Vertex { var x: Double; var y: Double; var a: [Float] }
/// A case's vertices as the vertex function computes them (a quad's by `mix` in float) and the viewport maps them.
func vertices(_ kind: String, _ q: [Float]) -> [Vertex] {
    // (a `quad1024` is drawn through a 1024 × 1024 viewport at the origin)
    let (w, h) = kind == "quad1024" ? (1024.0, 1024.0) : (Double(W), Double(H))
    func window(_ x: Float, _ y: Float) -> (Double, Double) { ((Double(x) + 1) / 2 * w, (1 - Double(y)) / 2 * h) }
    if kind == "triangle" {
        return (0..<3).map { i in
            let (x, y) = window(q[4 * i], q[4 * i + 1])
            return Vertex(x: x, y: y, a: [q[4 * i + 2], q[4 * i + 3]])
        }
    }
    return (0..<4).map { i in
        let c: [Float] = [Float(i & 1), Float(i >> 1)]
        let p = (0..<2).map { k in q[k] + (q[k + 2] - q[k]) * c[k] }
        let a = (0..<2).map { k in q[4 + k] + (q[6 + k] - q[4 + k]) * c[k] }
        let (x, y) = window(p[0], p[1])
        return Vertex(x: x, y: y, a: a)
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
    case "tile32":
        // base: the third vertex; float deltas; exact gradients; the tile's corner value rounded to nearest; then truncated
        let (p0, p1, p2) = (t[2], t[0], t[1])
        let dx1 = p1.x - p0.x, dy1 = p1.y - p0.y, dx2 = p2.x - p0.x, dy2 = p2.y - p0.y, dd = dx1 * dy2 - dx2 * dy1
        let d1 = Double(p1.a[c] - p0.a[c]), d2 = Double(p2.a[c] - p0.a[c])
        let A = (d1 * dy2 - d2 * dy1) / dd, B = (d2 * dx1 - d1 * dx2) / dd
        let tx = (px / 32).rounded(.down) * 32, ty = (py / 32).rounded(.down) * 32
        let C = Float(Double(p0.a[c]) + A * (tx - p0.x) + B * (ty - p0.y))
        let v = Double(C) + Double(Float(A)) * (px - tx) + Double(Float(B)) * (py - ty)
        let f = Float(v)
        return abs(Double(f)) > abs(v) ? (v > 0 ? f.nextDown : f.nextUp) : f
    case "tile25":
        let (p0, p1, p2) = (t[2], t[0], t[1])
        func rb(_ x: Double, _ bits: Int) -> Double {
            if x == 0 { return 0 }
            let e = Double(Int(floor(log2(abs(x))))), s = pow(2.0, Double(bits - 1) - e)
            return (x * s).rounded() / s
        }
        // positions in 1/256 px (snapped by the caller): edge products exact
        let X = [p0.x, p1.x, p2.x].map { ($0 * 256).rounded() }, Y = [p0.y, p1.y, p2.y].map { ($0 * 256).rounded() }
        let dx1 = X[1] - X[0], dy1 = Y[1] - Y[0], dx2 = X[2] - X[0], dy2 = Y[2] - Y[0]
        let R = rb(1 / rb(dx1 * dy2 - dx2 * dy1, 25), 25)
        let d1 = Double(p1.a[c] - p0.a[c]), d2 = Double(p2.a[c] - p0.a[c])
        let A = (d1 * dy2 - d2 * dy1) * R * 256, B = (d2 * dx1 - d1 * dx2) * R * 256   // per pixel
        let tx = (px / 32).rounded(.down) * 32, ty = (py / 32).rounded(.down) * 32
        let C = Float(Double(p0.a[c]) + rb(A * (tx - p0.x) + B * (ty - p0.y), 27))
        let v = Double(C) + Double(Float(A)) * (px - tx) + Double(Float(B)) * (py - ty)
        let f = Float(v)
        return abs(Double(f)) > abs(v) ? (v > 0 ? f.nextDown : f.nextUp) : f
    case "plane32", "plane32v0":
        // the plane through the three vertices: a = A·x + B·y + C
        let A = ((Double(a1) - Double(a0)) * (y2 - y0) - (Double(a2) - Double(a0)) * (y1 - y0)) / den
        let B = ((Double(a2) - Double(a0)) * (x1 - x0) - (Double(a1) - Double(a0)) * (x2 - x0)) / den
        if model == "plane32" {
            let C = Float(Double(a0) - A * x0 - B * y0)
            return C.addingProduct(Float(B), Float(py)).addingProduct(Float(A), Float(px))
        }
        return a0.addingProduct(Float(B), Float(py - y0)).addingProduct(Float(A), Float(px - x0))
    default:
        fatalError("model \(model)")
    }
}

let models = args.count > 2 ? Array(args.dropFirst(2)) : ["lerp64", "bary32", "base32", "persp32", "fixed", "plane32", "plane32v0", "tile32", "tile25"]
let snaps: [Int?] = [nil, 8]
for (name, kind, q) in cases {
    guard let measured = measured(name) else { continue }
    print(name)
    for model in models {
        for bits in snaps {
            let v = vertices(kind, q).map { Vertex(x: snapped($0.x, bits), y: snapped($0.y, bits), a: $0.a) }
            let triangles = kind == "triangle" ? [v] : [[v[0], v[1], v[2]], [v[1], v[3], v[2]]]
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
                        worst[c] = max(worst[c], Int(min(d, 1 << 30)))
                    }
                }
            }
            let snap = bits.map { "1/\(1 << $0)" } ?? "exact"
            let label = "  " + model.padding(toLength: 10, withPad: " ", startingAt: 0) + " snap " + snap.padding(toLength: 6, withPad: " ", startingAt: 0)
            print(label + String(format: " u: %6.2f%% exact, max %d | v: %6.2f%% exact, max %d",
                                 100 * Double(same[0]) / Double(max(covered, 1)), worst[0], 100 * Double(same[1]) / Double(max(covered, 1)), worst[1]))
        }
    }
}
