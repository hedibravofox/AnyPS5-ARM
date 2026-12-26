import Foundation

enum TranslatedParts {
    static let listName = "parts.txt"

    private struct Split: Decodable {
        let shards: Int
        let modules: [String: Int]
    }

    static func expected(in work: URL) -> Set<String>? {
        guard let data = try? Data(contentsOf: work.appendingPathComponent("translation.json")), let split = try? JSONDecoder().decode(Split.self, from: data),
              ([split.shards] + split.modules.values).allSatisfy({ (1...4096).contains($0) }) else { return nil }
        let objects = work.appendingPathComponent("objects")
        var names = Set((0..<split.shards).map { "shard\($0).o" })
        for (module, shards) in split.modules {
            if shards == 1 || FileManager.default.fileExists(atPath: objects.appendingPathComponent("\(module).o").path) {
                names.insert("\(module).o")
            } else {
                names.formUnion((0..<shards).map { "\(module)-shard\($0).o" })
            }
        }
        return names
    }

    static func areWhole(in work: URL) -> Bool {
        guard let expected = expected(in: work) else { return false }
        let objects = work.appendingPathComponent("objects")
        guard FileManager.default.fileExists(atPath: work.appendingPathComponent(listName).path) else {
            return expected.allSatisfy { isObject(objects.appendingPathComponent($0)) }
        }
        guard let listed = list(in: work), expected.isSubset(of: listed.keys) else { return false }
        return listed.allSatisfy { name, digest in (try? FileDigest.sha256(objects.appendingPathComponent(name))) == digest }
    }

    static func writeList(in work: URL) throws {
        let objects = work.appendingPathComponent("objects")
        let lines = try names(in: objects).map { try FileDigest.sha256(objects.appendingPathComponent($0)) + " " + $0 + "\n" }
        try lines.joined().write(to: work.appendingPathComponent(listName), atomically: true, encoding: .utf8)
    }

    static func removeDamaged(in work: URL) throws {
        let objects = work.appendingPathComponent("objects")
        guard FileManager.default.fileExists(atPath: objects.path) else { return }
        for name in try names(in: objects) where !isObject(objects.appendingPathComponent(name)) {
            try FileManager.default.removeItem(at: objects.appendingPathComponent(name))
        }
    }

    private static func names(in objects: URL) throws -> [String] {
        try FileManager.default.contentsOfDirectory(atPath: objects.path).filter { $0.hasSuffix(".o") }.sorted()
    }

    private static func list(in work: URL) -> [String: String]? {
        guard let text = try? String(contentsOf: work.appendingPathComponent(listName), encoding: .utf8) else { return nil }
        var found: [String: String] = [:]
        for line in text.split(separator: "\n") {
            let words = line.split(separator: " ", maxSplits: 1)
            guard words.count == 2, words[0].count == 64, !words[1].contains("/") else { return nil }
            found[String(words[1])] = String(words[0])
        }
        return found
    }

    static func isObject(_ file: URL) -> Bool {
        guard let data = try? Data(contentsOf: file, options: .alwaysMapped) else { return false }
        let size = UInt64(data.count)
        func holds(_ offset: UInt64, _ length: UInt64) -> Bool { offset <= size && length <= size - offset }
        func word(_ offset: Int) -> UInt32 { data.withUnsafeBytes { UInt32(littleEndian: $0.loadUnaligned(fromByteOffset: offset, as: UInt32.self)) } }
        func long(_ offset: Int) -> UInt64 { data.withUnsafeBytes { UInt64(littleEndian: $0.loadUnaligned(fromByteOffset: offset, as: UInt64.self)) } }
        guard holds(0, 32), word(0) == 0xfeed_facf, word(4) == 0x0100_000c, word(12) == 1, holds(32, UInt64(word(20))) else { return false }
        let end = 32 + Int(word(20))
        var command = 32
        var hasSections = false
        var hasSymbols = false
        for _ in 0..<word(16) {
            guard command + 8 <= end else { return false }
            let length = Int(word(command + 4))
            guard length >= 8, command + length <= end else { return false }
            switch word(command) {
            case 0x19:
                guard length >= 72, UInt64(length - 72) / 80 >= UInt64(word(command + 64)), holds(long(command + 40), long(command + 48)) else { return false }
                for index in 0..<Int(word(command + 64)) {
                    let section = command + 72 + index * 80
                    let takesNoRoom = [1, 0xc, 0x12].contains(word(section + 64) & 0xff)
                    guard takesNoRoom || holds(UInt64(word(section + 48)), long(section + 40)), holds(UInt64(word(section + 56)), UInt64(word(section + 60)) * 8) else { return false }
                    hasSections = true
                }
            case 0x2:
                guard length >= 24, holds(UInt64(word(command + 8)), UInt64(word(command + 12)) * 16), holds(UInt64(word(command + 16)), UInt64(word(command + 20))) else { return false }
                hasSymbols = true
            default:
                break
            }
            command += length
        }
        return hasSections && hasSymbols
    }
}
