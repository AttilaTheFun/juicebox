// gpu-precision mathfit: a model of a GPU's float32 reciprocal and reciprocal square root, fitted black-box to what
// sweep.swift measured, written as a C header for juicebox's lavapipe (mesa/lavapipe-like-metal.patch).
//
//   swiftc -O mathfit.swift -o mathfit && ./mathfit <sweep directory> <out.h>
//
// Reads rcp.b0.bin (every float in [1, 2)), rsqrt.b0.bin and rsqrt.b1.bin (every float in [1, 2) and [2, 4)), the
// outputs sweep.swift wrote on the measured GPU. Each is a function of the mantissa (and, for rsqrt, the exponent's
// parity), so each is fitted over one binade: the GPU's error against the correctly rounded value, in units in the last
// place of that value, as a quadratic in the position within each of SEGMENTS equal segments of the mantissa (least
// squares). The model's value is then RN(f(x) + e(x) * ulp(RN(f(x)))), f computed in double. The header holds only the
// coefficients (and how well they reproduce the measurement), not the measured outputs, which stay with whoever
// measured them.
import Foundation

let args = CommandLine.arguments
guard args.count == 3 else { print("usage: mathfit <sweep directory> <out.h>"); exit(2) }
let segments = 256, degree = 2
let entries = 1 << 23, perSegment = entries / segments

func measured(_ name: String) -> [UInt32] {
    let d = try! Data(contentsOf: URL(fileURLWithPath: args[1]).appendingPathComponent(name))
    guard d.count == entries * 4 else { print("\(name): \(d.count) bytes, not \(entries * 4)"); exit(1) }
    return d.withUnsafeBytes { Array($0.bindMemory(to: UInt32.self)) }
}
/// the correctly rounded float's ulp (the distance to the next float up, for the positive values here)
func ulp(_ r: Float) -> Double { Double(r.nextUp) - Double(r) }

struct Fit { var name: String; var exponent: Int; var reference: (Double) -> Double; var coefficients: [[Double]] = []; var same = 0; var rn = 0 }

/// least squares of a polynomial of `degree` in t through (t, y): the normal equations, solved by Gaussian elimination
func polyfit(_ t: [Double], _ y: [Double]) -> [Double] {
    let n = degree + 1
    var a = [[Double]](repeating: [Double](repeating: 0, count: n + 1), count: n)
    for (ti, yi) in zip(t, y) {
        var p = [Double](repeating: 1, count: n)
        for k in 1..<n { p[k] = p[k - 1] * ti }
        for r in 0..<n {
            for c in 0..<n { a[r][c] += p[r] * p[c] }
            a[r][n] += p[r] * yi
        }
    }
    for c in 0..<n {
        let pivot = (c..<n).max { abs(a[$0][c]) < abs(a[$1][c]) }!
        a.swapAt(c, pivot)
        for r in 0..<n where r != c {
            let f = a[r][c] / a[c][c]
            for k in c...n { a[r][k] -= f * a[c][k] }
        }
    }
    return (0..<n).map { a[$0][n] / a[$0][$0] }  // c0 + c1 t + c2 t^2
}
func model(_ c: [Double], _ t: Double, _ exact: Double) -> Float {
    var e = 0.0
    for k in stride(from: c.count - 1, through: 0, by: -1) { e = e * t + c[k] }
    return Float(exact + e * ulp(Float(exact)))
}

var fits = [
    Fit(name: "rcp", exponent: 0, reference: { 1 / $0 }),
    Fit(name: "rsqrt", exponent: 0, reference: { 1 / $0.squareRoot() }),
    Fit(name: "rsqrt", exponent: 1, reference: { 1 / $0.squareRoot() }),
]
for i in fits.indices {
    let out = measured("\(fits[i].name).b\(fits[i].exponent).bin")
    let base = UInt32(fits[i].exponent + 127) << 23
    let t = (0..<perSegment).map { Double($0) / Double(perSegment) }
    for s in 0..<segments {
        var exact = [Double](), err = [Double]()
        for j in 0..<perSegment {
            let m = s * perSegment + j
            let x = Double(Float(bitPattern: base | UInt32(m)))
            let e = fits[i].reference(x), got = Double(Float(bitPattern: out[m]))
            exact.append(e)
            err.append((got - e) / ulp(Float(e)))
        }
        let c = polyfit(t, err)
        fits[i].coefficients.append(c)
        for j in 0..<perSegment {
            let m = s * perSegment + j
            if model(c, t[j], exact[j]).bitPattern == out[m] { fits[i].same += 1 }
            if Float(exact[j]).bitPattern == out[m] { fits[i].rn += 1 }
        }
    }
    func pct(_ n: Int) -> String { String(format: "%.3f%%", 100 * Double(n) / Double(entries)) }
    print("\(fits[i].name) [\(1 << fits[i].exponent), \(2 << fits[i].exponent)): the model gives the measured value for \(pct(fits[i].same)) of the floats, the correctly rounded value is it for \(pct(fits[i].rn))")
}

var h = """
/*
 * juicebox: a GPU's float32 reciprocal and reciprocal square root, as a model fitted black-box (tools/gpu-precision's
 * mathfit.swift, from what sweep.swift measured; its provenance in tools/gpu-precision/FINDINGS.md, "float32 rcp and
 * rsqrt"). Generated: do not edit.
 *
 * For x in a binade (rcp: [1, 2); rsqrt: [1, 2) and [2, 4)), with m its 23-bit mantissa, s = m >> \(23 - Int(log2(Double(segments)))) and
 * t = (m mod \(perSegment)) / \(perSegment): value = RN(f(x) + (c0 + c1 t + c2 t^2) * ulp(RN(f(x)))), f(x) = 1/x or 1/sqrt(x) in double,
 * c = the row s of the function's table below.
 *
 */
#define LP_APPLE_MATH_MODEL_SEGMENTS \(segments)
#define LP_APPLE_MATH_MODEL_TERMS \(degree + 1)

"""
for f in fits {
    let ident = "lp_apple_math_model_\(f.name)\(f.name == "rsqrt" ? "\(f.exponent)" : "")"
    h += String(format: "/* %@ on [%d, %d): reproduces the measured value for %.3f%% of the floats (correctly rounded: %.3f%%) */\n",
                f.name, 1 << f.exponent, 2 << f.exponent, 100 * Double(f.same) / Double(entries), 100 * Double(f.rn) / Double(entries))
    h += "static const double \(ident)[\(segments)][\(degree + 1)] = {\n"
    for c in f.coefficients { h += "   {" + c.map { String(format: "%a", $0) }.joined(separator: ", ") + "},\n" }
    h += "};\n\n"
}
try! h.write(toFile: args[2], atomically: true, encoding: .utf8)
print("wrote \(args[2])")
