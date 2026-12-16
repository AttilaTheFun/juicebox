// text-and-qr: what CI's screenshot checks ask of Vision and CoreImage, on images drawn here: fast text recognition
// ("HELLO 123"), and a QR code read by Vision's barcode request and by CoreImage's detector ("juicebox-qr-42"). A Mac
// VM (xcode_27_2) answers all three; accurate text recognition needs the Neural Engine and fails there too, so it is
// printed, not required. Exit status 0 only when all three are right.
// xcrun swiftc -O -o /tmp/text-and-qr text-and-qr.swift && /tmp/text-and-qr
import CoreGraphics
import CoreImage
import CoreText
import Foundation
import Vision

let w = 640, h = 240
let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: CGColorSpaceCreateDeviceRGB(),
    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
ctx.setFillColor(CGColor(red: 1, green: 1, blue: 1, alpha: 1))
ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
let font = CTFontCreateWithName("Helvetica" as CFString, 72, nil)
let attributed = NSAttributedString(string: "HELLO 123", attributes: [NSAttributedString.Key(kCTFontAttributeName as String): font])
ctx.textPosition = CGPoint(x: 30, y: 90)
CTLineDraw(CTLineCreateWithAttributedString(attributed), ctx)
let text = ctx.makeImage()!

let message = "juicebox-qr-42"
let generator = CIFilter(name: "CIQRCodeGenerator", parameters: ["inputMessage": message.data(using: .utf8)!, "inputCorrectionLevel": "M"])!
let code = generator.outputImage!.transformed(by: CGAffineTransform(scaleX: 10, y: 10))
let padded = code.transformed(by: CGAffineTransform(translationX: 40, y: 40))
    .composited(over: CIImage(color: .white).cropped(to: code.extent.insetBy(dx: -40, dy: -40).offsetBy(dx: 40, dy: 40)))
let qr = CIContext().createCGImage(padded, from: padded.extent)!

func perform(_ request: VNRequest, on image: CGImage) -> [VNObservation] {
    do {
        try VNImageRequestHandler(cgImage: image).perform([request])
        return request.results ?? []
    } catch {
        print("  (\(error))")
        return []
    }
}
func strings(_ observations: [VNObservation]) -> String {
    observations.compactMap { ($0 as? VNRecognizedTextObservation)?.topCandidates(1).first?.string }.joined(separator: "|")
}

let fast = VNRecognizeTextRequest()
fast.recognitionLevel = .fast
let fastText = strings(perform(fast, on: text))
let accurate = VNRecognizeTextRequest()
accurate.recognitionLevel = .accurate
let accurateText = strings(perform(accurate, on: text))
let visionQR = perform(VNDetectBarcodesRequest(), on: qr).compactMap { ($0 as? VNBarcodeObservation)?.payloadStringValue }.joined(separator: "|")
let detector = CIDetector(ofType: CIDetectorTypeQRCode, context: nil, options: [CIDetectorAccuracy: CIDetectorAccuracyHigh])!
let detectorQR = detector.features(in: CIImage(cgImage: qr)).compactMap { ($0 as? CIQRCodeFeature)?.messageString }.joined(separator: "|")

let checks = [("fast text", fastText, "HELLO 123"), ("QR (Vision)", visionQR, message), ("QR (CIDetector)", detectorQR, message)]
var failed = false
for (name, got, wanted) in checks {
    let right = got == wanted
    failed = failed || !right
    print("\(right ? "ok  " : "FAIL") \(name): \"\(got)\"\(right ? "" : " (wanted \"\(wanted)\")")")
}
print("     accurate text (not required: needs the Neural Engine): \"\(accurateText)\"")
exit(failed ? 1 : 0)
