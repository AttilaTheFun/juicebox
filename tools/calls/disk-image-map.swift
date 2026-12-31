// The volume of a hybrid image (hdiutil makehybrid -hfs: an Apple partition map) as an image of another make.
//   disk-image-map <hybrid> <out> none     the volume alone, no partition map
//   disk-image-map <hybrid> <out> guid     in a GUID partition map, as `hdiutil create` makes them
import Foundation

let hybrid = [UInt8](try! Data(contentsOf: URL(fileURLWithPath: CommandLine.arguments[1])))
func big(_ at: Int) -> Int { hybrid[at..<at + 4].reduce(0) { $0 << 8 | Int($1) } }
guard let entry = (1..<8).map({ $0 * 512 }).first(where: { hybrid[$0] == 0x50 && String(decoding: hybrid[$0 + 48..<$0 + 57], as: UTF8.self) == "Apple_HFS" }) else { fatalError("no volume") }
let volume = Array(hybrid[big(entry + 8) * 512..<(big(entry + 8) + big(entry + 12)) * 512])

func little<T: FixedWidthInteger>(_ value: T) -> [UInt8] { withUnsafeBytes(of: value.littleEndian) { Array($0) } }
func guid(_ text: String) -> [UInt8] {
    let b = withUnsafeBytes(of: UUID(uuidString: text)!.uuid) { Array($0) }
    return [b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6]] + b[8...]
}
func sum(_ bytes: [UInt8]) -> UInt32 {
    ~bytes.reduce(~UInt32(0)) { crc, byte in (0..<8).reduce(crc ^ UInt32(byte)) { crc, _ in crc >> 1 ^ (crc & 1 == 1 ? 0xEDB8_8320 : 0) } }
}
func padded(_ bytes: [UInt8], _ count: Int) -> [UInt8] { bytes + [UInt8](repeating: 0, count: count - bytes.count) }

var out = volume
if CommandLine.arguments[3] == "guid" {
    let count = volume.count / 512, blocks = UInt64(40 + count + 34)
    let entries = padded(guid("48465300-0000-11AA-AA11-00306543ECAC") + guid("E4E0D8DB-69A9-49FF-8D7A-7A19AFA26085") + little(UInt64(40)) + little(UInt64(40 + count - 1))
        + little(UInt64(0)) + "disk image".utf16.flatMap { little($0) }, 128 * 128)
    func header(at here: UInt64, other: UInt64, entries at: UInt64) -> [UInt8] {
        func header(_ crc: UInt32) -> [UInt8] {
            Array("EFI PART".utf8) + little(UInt32(0x10000)) + little(UInt32(92)) + little(crc) + little(UInt32(0)) + little(here) + little(other) + little(UInt64(34)) + little(blocks - 34)
                + guid("39B7F9D9-16A0-431D-B73D-EB13B85F9C12") + little(at) + little(UInt32(128)) + little(UInt32(128)) + little(sum(entries))
        }
        return padded(header(sum(header(0))), 512)
    }
    out = [UInt8](repeating: 0, count: 446) + [0, 255, 255, 255, 0xEE, 255, 255, 255] + little(UInt32(1)) + little(UInt32(blocks - 1)) + [UInt8](repeating: 0, count: 48) + [0x55, 0xAA]
    out += header(at: 1, other: blocks - 1, entries: 2) + entries + [UInt8](repeating: 0, count: 6 * 512) + volume
    out = padded(out, (Int(blocks) - 33) * 512) + entries + header(at: blocks - 1, other: 1, entries: blocks - 33)
}
try! Data(out).write(to: URL(fileURLWithPath: CommandLine.arguments[2]))
