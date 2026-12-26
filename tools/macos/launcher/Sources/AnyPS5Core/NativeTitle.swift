import CryptoKit
import Darwin
import Foundation

public enum CopyKind: String, Codable, CaseIterable, Sendable {
    case native
    case rosetta

    var suffix: String { self == .native ? "-native" : "" }
}

extension Toolkit {
    public var translator: URL { root.appendingPathComponent("translator") }
    public var callingTables: URL { root.appendingPathComponent("host_abi.c") }
    public var nativeScript: URL { root.appendingPathComponent("scripts/package_native_title.py") }

    public var kind: CopyKind {
        let fileManager = FileManager.default
        let native = fileManager.isExecutableFile(atPath: translator.appendingPathComponent("aps5-translator").path)
            && fileManager.fileExists(atPath: callingTables.path) && fileManager.fileExists(atPath: nativeScript.path)
        return native ? .native : .rosetta
    }

    public static func isOlder(_ chosen: Toolkit?, than builtIn: Toolkit?) -> Bool { builtIn?.kind == .native && chosen?.kind == .rosetta }

    var translatorOutput: TranslatorOutput? {
        (try? String(contentsOf: translator.appendingPathComponent("output.txt"), encoding: .utf8)).flatMap(TranslatorOutput.init)
    }

    func translatorDigest() throws -> String {
        let libraries = translator.appendingPathComponent("lib")
        let names = ((try? FileManager.default.contentsOfDirectory(atPath: libraries.path)) ?? []).sorted()
        return try FileDigest.of([translator.appendingPathComponent("aps5-translator")] + names.map { libraries.appendingPathComponent($0) })
    }
}

struct TranslatorOutput: Equatable {
    let version: String
    let formerly: [String]

    init?(_ text: String) {
        var lines = text.components(separatedBy: "\n")
        guard lines.popLast() == "", let version = lines.first else { return nil }
        func matches(_ line: String, _ pattern: String) -> Bool { line.range(of: "\\A(?:\(pattern))\\z", options: .regularExpression) != nil }
        let shared = matches(version, "output [1-9][0-9]*")
        guard shared || (lines.count == 1 && matches(version, "output [0-9]+\\+[0-9a-f]{64}")) else { return nil }
        let former = lines.dropFirst()
        guard former.allSatisfy({ matches($0, "formerly [0-9a-f]{64}") }) else { return nil }
        self.version = version
        formerly = former.map { String($0.dropFirst("formerly ".count)) }
    }
}

extension FileDigest {
    static func of(_ files: [URL]) throws -> String {
        var hasher = SHA256()
        for file in files {
            hasher.update(data: Data((file.lastPathComponent + "\n").utf8))
            try update(&hasher, with: file)
        }
        return hex(hasher.finalize())
    }
}

public struct TranslationProgress: Sendable {
    public private(set) var total = 0
    public private(set) var done = 0

    public init() {}

    public mutating func read(_ line: String) -> Double? {
        if line.hasPrefix("started "), let names = line.range(of: " at once: ") {
            let rest = line[names.upperBound...]
            total = rest == "nothing left" ? 0 : rest.split(separator: " ").count
            done = 0
            return total == 0 ? 1 : 0
        }
        guard total > 0, line.contains(" exit 0 | ") else { return nil }
        done = min(done + 1, total)
        return Double(done) / Double(total)
    }
}

public struct NativeTools: Sendable {
    public let python: URL

    public init(python: URL) { self.python = python }

    public static func find(developer: URL? = DevTools.developerFolder()) -> NativeTools? {
        guard let developer else { return nil }
        let python = developer.appendingPathComponent("usr/bin/python3")
        return FileManager.default.isExecutableFile(atPath: python.path) ? NativeTools(python: python) : nil
    }
}

public struct ToolsMissing: LocalizedError, Equatable, Sendable {
    public init() {}
    public var errorDescription: String? { "Apple's command line tools are not installed; a native game needs them" }
}

public struct CopyRuns: LocalizedError, Equatable, Sendable {
    public let bundle: URL
    public var errorDescription: String? { "the game is running; close it, then try again (\(bundle.lastPathComponent))" }
}

enum NativeSaves {
    static func processes(in bundle: URL) -> Bool {
        let folder = NSString.path(withComponents: Installer.canonical(bundle)) + "/"
        let count = proc_listallpids(nil, 0)
        guard count > 0 else { return false }
        var pids = [pid_t](repeating: 0, count: Int(count) + 64)
        let filled = proc_listallpids(&pids, Int32(pids.count * MemoryLayout<pid_t>.stride))
        guard filled > 0 else { return false }
        var buffer = [CChar](repeating: 0, count: 4 * Int(MAXPATHLEN))
        return pids.prefix(Int(filled)).contains { pid in
            pid > 0 && proc_pidpath(pid, &buffer, UInt32(buffer.count)) > 0 && String(cString: buffer).hasPrefix(folder)
        }
    }

    static func copy(from sources: [URL], to target: URL) throws {
        let fileManager = FileManager.default
        guard let source = sources.first(where: { source in Installer.savedParts.contains { fileManager.fileExists(atPath: source.appendingPathComponent($0).path) } }) else { return }
        try fileManager.createDirectory(at: target, withIntermediateDirectories: true)
        for part in Installer.savedParts {
            let item = source.appendingPathComponent(part)
            guard let type = (try? fileManager.attributesOfItem(atPath: item.path))?[.type] as? FileAttributeType, type != .typeSymbolicLink else { continue }
            let copy = target.appendingPathComponent(part)
            guard copyfile(item.path, copy.path, nil, copyfile_flags_t(COPYFILE_CLONE | COPYFILE_RECURSIVE)) == 0 else {
                throw InstallError("copy the saves (\(part)): \(String(cString: strerror(errno)))")
            }
            guard try same(item, copy) else { throw InstallError("the copy of the saves differs from the original (\(part))") }
        }
    }

    static func same(_ first: URL, _ second: URL) throws -> Bool {
        let fileManager = FileManager.default
        func type(_ url: URL) throws -> FileAttributeType? { try fileManager.attributesOfItem(atPath: url.path)[.type] as? FileAttributeType }
        let kind = try type(first)
        guard kind == (try type(second)) else { return false }
        switch kind {
        case .typeDirectory?:
            let names = try fileManager.contentsOfDirectory(atPath: first.path).sorted()
            guard names == (try fileManager.contentsOfDirectory(atPath: second.path).sorted()) else { return false }
            return try names.allSatisfy { try same(first.appendingPathComponent($0), second.appendingPathComponent($0)) }
        case .typeSymbolicLink?:
            return try fileManager.destinationOfSymbolicLink(atPath: first.path) == fileManager.destinationOfSymbolicLink(atPath: second.path)
        default:
            return fileManager.contentsEqual(atPath: first.path, andPath: second.path)
        }
    }
}

extension Installer {
    static let translationKey = "translated-from.txt"
    static let translatorKey = "translated-with.txt"
    static let linkKey = "linked-with.txt"

    public static func translation(for game: Game, root: URL) -> URL {
        root.appendingPathComponent(GameLibrary.storeName).appendingPathComponent("Translated").appendingPathComponent(copyName(for: game, kind: .native))
    }

    static func translationJobs(background: Bool, cores: Int = ProcessInfo.processInfo.activeProcessorCount, memory: UInt64 = ProcessInfo.processInfo.physicalMemory) -> Int {
        max(1, min(background ? 2 : 4, cores / 2, Int(memory >> 30) / 6))
    }

    func translate(_ source: URL, root: URL) throws -> URL {
        guard let tools = nativeTools() else { throw ToolsMissing() }
        let fileManager = FileManager.default
        let work = Installer.translation(for: game, root: root)
        try fileManager.createDirectory(at: work, withIntermediateDirectories: true)
        let environment = ProcessInfo.processInfo.environment.filter { !$0.key.hasPrefix("PYTHON") }.merging(["PYTHONDONTWRITEBYTECODE": "1"]) { $1 }
        func script(_ arguments: [String], status: (@Sendable (String) -> Void)? = nil) throws {
            try runTool(tools.python, [toolkit.nativeScript.path] + arguments, environment: environment, status: status)
        }

        let listing = work.appendingPathComponent("title.json")
        try? fileManager.removeItem(at: listing)
        try? fileManager.removeItem(at: work.appendingPathComponent("inputs"))
        do {
            try script(["prepare", "--dump", source.path, "--work", work.path, "--patches", toolkit.patches.path])
        } catch let failure as ToolFailed where failure.code == 1 && fileManager.fileExists(atPath: listing.path) {
            log("\(game.titleID): a patch does not fit this version of the game and is left out")
        }

        let inputs = work.appendingPathComponent("inputs")
        let elves = try fileManager.contentsOfDirectory(atPath: inputs.path).sorted().map { inputs.appendingPathComponent($0) }
        let code = try FileDigest.of(elves)
        let program = try toolkit.translatorDigest()
        let output = toolkit.translatorOutput
        let key = code + " " + (output?.version ?? program)
        let keyFile = work.appendingPathComponent(Installer.translationKey)
        let programFile = work.appendingPathComponent(Installer.translatorKey)
        let linkKeyFile = work.appendingPathComponent(Installer.linkKey)
        let partsFile = work.appendingPathComponent(TranslatedParts.listName)
        let linked = work.appendingPathComponent("link")
        let linkKey = key + " " + toolkit.version
        let earlier = try? String(contentsOf: keyFile, encoding: .utf8)
        if earlier == key, (try? String(contentsOf: linkKeyFile, encoding: .utf8)) == linkKey, fileManager.fileExists(atPath: linked.appendingPathComponent("eboot").path) {
            log("\(game.titleID): the game's code and the engine are unchanged, the translated program is reused")
            progress(.relink, 1)
            return linked
        }

        let finished = fileManager.fileExists(atPath: linkKeyFile.path) || fileManager.fileExists(atPath: partsFile.path)
        let fits = earlier == key || (output?.formerly ?? []).contains { earlier == code + " " + $0 }
        let sameProgram = earlier == key && (output == nil || (try? String(contentsOf: programFile, encoding: .utf8)) == program)
        let kept = fits && finished && TranslatedParts.areWhole(in: work)
        if kept {
            log("\(game.titleID): the translated parts are kept, the game is only linked again")
        } else if sameProgram && !finished {
            log("\(game.titleID): the stopped translation goes on")
            try TranslatedParts.removeDamaged(in: work)
        } else {
            log("\(game.titleID): " + (fits ? "the translated parts are incomplete or damaged, " : "") + "the game is translated in full")
            for name in [Installer.linkKey, TranslatedParts.listName, "objects", "link", "logs", "translation.json", "translate-results.txt"] {
                let item = work.appendingPathComponent(name)
                if fileManager.fileExists(atPath: item.path) { try fileManager.removeItem(at: item) }
            }
        }
        try program.write(to: programFile, atomically: true, encoding: .utf8)
        if earlier != key { try key.write(to: keyFile, atomically: true, encoding: .utf8) }

        let step = kept ? Step.link : .translate
        progress(step, 0)
        let counted = Locked(TranslationProgress())
        try script(["translate", "--work", work.path, "--translator", toolkit.translator.path,
                    "--jobs", String(Installer.translationJobs(background: background)), "--min-free-gb", "5"]) { line in
            if let fraction = counted.withLock({ $0.read(line) }), !kept { self.progress(step, fraction * 0.95) }
        }
        if !kept || !fileManager.fileExists(atPath: partsFile.path) { try TranslatedParts.writeList(in: work) }
        try? fileManager.removeItem(at: linkKeyFile)
        try script(["link", "--work", work.path, "--libs", toolkit.libraries.path, "--translator", toolkit.translator.path, "--host-abi", toolkit.callingTables.path])
        try linkKey.write(to: linkKeyFile, atomically: true, encoding: .utf8)
        progress(step, 1)
        return linked
    }

    func nativeSaves(root: URL) -> [URL] {
        [Installer.dataFolder(for: game, root: root, kind: .native).appendingPathComponent("game"), Installer.keptSaves(data: Installer.dataFolder(for: game, root: root, kind: .native))]
    }

    func refuseRunningCopy(root: URL) throws {
        guard !nativeSaves(root: root).contains(where: { FileManager.default.fileExists(atPath: $0.path) }) else { return }
        let bundle = Installer.bundle(for: game, root: root, kind: .rosetta)
        if copyRuns(bundle) { throw CopyRuns(bundle: bundle) }
    }

    func copySaves(root: URL, through work: URL) throws -> Bool {
        let fileManager = FileManager.default
        let own = nativeSaves(root: root)
        guard !own.contains(where: { fileManager.fileExists(atPath: $0.path) }) else { return false }
        let older = Installer.dataFolder(for: game, root: root, kind: .rosetta)
        let bundle = Installer.bundle(for: game, root: root, kind: .rosetta)
        if copyRuns(bundle) { throw CopyRuns(bundle: bundle) }
        let copied = work.appendingPathComponent("saves")
        try NativeSaves.copy(from: [older.appendingPathComponent("game"), Installer.keptSaves(data: older)], to: copied)
        if copyRuns(bundle) { throw CopyRuns(bundle: bundle) }
        guard fileManager.fileExists(atPath: copied.path) else { return false }
        try fileManager.createDirectory(at: own[1].deletingLastPathComponent(), withIntermediateDirectories: true)
        try fileManager.moveItem(at: copied, to: own[1])
        return true
    }
}

extension Game {
    public func bundleIdentifier(of kind: CopyKind) -> String { bundleIdentifier + (kind == .native ? ".native" : "") }
}
