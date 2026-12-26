import XCTest
@testable import AnyPS5Core

final class NativeTitleTests: XCTestCase {
    var scratch: URL!
    let fm = FileManager.default

    override func setUpWithError() throws {
        scratch = fm.temporaryDirectory.appendingPathComponent("native-\(UUID().uuidString)")
        try fm.createDirectory(at: scratch, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws { try? fm.removeItem(at: scratch) }

    static let script = """
    import json, os, pathlib, struct, sys, time
    step, rest = sys.argv[1], sys.argv[2:]
    value = lambda name: pathlib.Path(rest[rest.index(name) + 1])
    here = pathlib.Path(__file__).resolve().parents[1]
    work = value("--work")
    with (here / "steps.txt").open("a") as steps:
        steps.write(step + "\\n")
    if step == "prepare":
        dump = value("--dump")
        (work / "inputs").mkdir(parents=True)
        (work / "inputs/eboot.elf").write_bytes((dump / "eboot.bin").read_bytes())
        (work / "title.json").write_text(json.dumps({"files": sorted(str(path.relative_to(dump)) for path in dump.rglob("*") if path.is_file())}))
        sys.exit(1 if (here / "patch-skipped").exists() else 0)
    if step == "translate":
        objects = work / "objects"
        objects.mkdir(exist_ok=True)
        (work / "translation.json").write_text(json.dumps({"shards": 2, "modules": {}}))
        output = lambda name: objects / (name + (".bin" if name == "discovery" else ".o"))
        code = (value("--translator") / "aps5-translator").read_bytes().ljust(64)
        machine = struct.pack("<8I", 0xfeedfacf, 0x100000c, 0, 1, 2, 176, 0, 0)
        segment = struct.pack("<2I16s4Q4I", 0x19, 152, b"", 0, 64, 208, 64, 7, 7, 1, 0)
        section = struct.pack("<16s16s2Q8I", b"__text", b"__TEXT", 0, 64, 208, 0, 0, 0, 0, 0, 0, 0)
        whole = machine + segment + section + struct.pack("<6I", 2, 24, 272, 1, 288, 8) + code + bytes(24)
        left = [name for name in ("discovery", "shard0", "shard1") if not output(name).exists()]
        print("started now, at most 4 at once: " + (" ".join(left) or "nothing left"), flush=True)
        for name in left:
            if name == "shard1" and (here / "stop").exists():
                print("shard1 exit 1 | 1 s real", flush=True)
                sys.exit(1)
            output(name).write_bytes(whole)
            with (here / "made.txt").open("a") as made:
                made.write(name + "\\n")
            print(name + " exit 0 | 1 s real", flush=True)
    if step == "link":
        assert value("--host-abi").read_text() == "tables"
        (work / "link").mkdir(exist_ok=True)
        (work / "link/eboot").write_text("native program")
    """

    func native(_ name: String = "native-toolkit", version: String = "0.3.0-aaaaaaaaaaaa") throws -> Toolkit {
        let folder = try FakeToolkit.make(in: scratch, name: name, version: version)
        for sub in ["translator/lib", "scripts"] { try fm.createDirectory(at: folder.appendingPathComponent(sub), withIntermediateDirectories: true) }
        try Data("translator".utf8).write(to: folder.appendingPathComponent("translator/aps5-translator"))
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: folder.appendingPathComponent("translator/aps5-translator").path)
        try Data("tables".utf8).write(to: folder.appendingPathComponent("host_abi.c"))
        try Data(NativeTitleTests.script.utf8).write(to: folder.appendingPathComponent("scripts/package_native_title.py"))
        return Toolkit(root: folder)
    }

    func rosetta() throws -> Toolkit {
        let folder = try FakeToolkit.make(in: scratch, name: "rosetta-toolkit")
        let relinker = "#!/bin/sh\nfor argument; do last=\"$argument\"; done\nmkdir -p \"$(dirname \"$last\")\"\necho relinked > \"$last\"\n"
        try Data(relinker.utf8).write(to: folder.appendingPathComponent("relinker"))
        return Toolkit(root: folder)
    }

    func dump(_ code: String = "\u{7F}ELF executable") throws -> (game: Game, root: URL) {
        let dump = scratch.appendingPathComponent("dump")
        try fm.createDirectory(at: dump.appendingPathComponent("sce_sys"), withIntermediateDirectories: true)
        try fm.createDirectory(at: dump.appendingPathComponent("sce_module"), withIntermediateDirectories: true)
        try Data(code.utf8).write(to: dump.appendingPathComponent("eboot.bin"))
        try Data("\u{7F}ELF module".utf8).write(to: dump.appendingPathComponent("sce_module/libgame.prx"))
        try Data(#"{"titleId": "PPSA00001"}"#.utf8).write(to: dump.appendingPathComponent("sce_sys/param.json"))
        let root = scratch.appendingPathComponent("games")
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        return (Game(folder: dump, titleID: "PPSA00001", name: "Test", version: "1.0", icon: nil, background: nil, music: nil, executable: .elf), root)
    }

    func installer(_ game: Game, _ toolkit: Toolkit, progress: @escaping @Sendable (Installer.Step, Double) -> Void = { _, _ in }) throws -> Installer {
        let installer = Installer(game: game, toolkit: toolkit, progress: progress, log: { _ in })
        guard let tools = NativeTools.find() else { throw XCTSkip("no command line tools") }
        installer.nativeTools = { tools }
        return installer
    }

    func lines(_ toolkit: Toolkit, _ name: String) -> [String] {
        ((try? String(contentsOf: toolkit.root.appendingPathComponent(name), encoding: .utf8)) ?? "").split(separator: "\n").map(String.init)
    }

    func contents(of folder: URL) throws -> [String: Data] {
        var found: [String: Data] = [:]
        for case let path as String in try XCTUnwrap(fm.enumerator(atPath: folder.path)) {
            let file = folder.appendingPathComponent(path)
            let link = try? fm.destinationOfSymbolicLink(atPath: file.path)
            found[path] = link.map { Data($0.utf8) } ?? (try? Data(contentsOf: file)) ?? Data()
        }
        return found
    }

    func save(_ text: String, in game: Game, _ root: URL, _ kind: CopyKind) throws -> URL {
        let file = Installer.dataFolder(for: game, root: root, kind: kind).appendingPathComponent("game/\(ProfileSaves.parts[0])/slot/data.bin")
        try fm.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data(text.utf8).write(to: file)
        return file
    }

    func testANativeVersionStandsBesideTheOldOneWithACopyOfItsSaves() throws {
        let (game, root) = try dump()
        let old = try installer(game, rosetta()).run(root: root)
        let oldSave = try save("progress", in: game, root, .rosetta)
        let oldData = Installer.dataFolder(for: game, root: root, kind: .rosetta)
        let (bundleBefore, dataBefore) = (try contents(of: old), try contents(of: oldData))
        XCTAssertEqual(Installer.bundle(for: game, root: root).path, old.path)

        let toolkit = try native()
        let new = try installer(game, toolkit).run(root: root)
        XCTAssertNotEqual(new.path, old.path)
        XCTAssertEqual(Installer.bundle(for: game, root: root).path, new.path)
        XCTAssertEqual(try String(contentsOf: new.appendingPathComponent("Contents/MacOS/eboot"), encoding: .utf8), "native program")
        XCTAssertEqual(Installer.record(of: new)?.kind, .native)
        XCTAssertEqual(Installer.record(of: old)?.kind, .rosetta)
        XCTAssertEqual(try contents(of: old), bundleBefore)
        XCTAssertEqual(try contents(of: oldData), dataBefore)
        let newSave = Installer.dataFolder(for: game, root: root, kind: .native).appendingPathComponent("game/\(ProfileSaves.parts[0])/slot/data.bin")
        XCTAssertEqual(try Data(contentsOf: newSave), try Data(contentsOf: oldSave))

        try Data("native progress".utf8).write(to: newSave)
        try Data("old progress".utf8).write(to: oldSave)
        _ = try installer(game, native("native-toolkit-2", version: "0.3.1-bbbbbbbbbbbb")).run(root: root)
        XCTAssertEqual(try String(contentsOf: newSave, encoding: .utf8), "native progress")
        XCTAssertEqual(try String(contentsOf: oldSave, encoding: .utf8), "old progress")

        Installer.remove(try Installer.uninstall(game, root: root))
        XCTAssertEqual(Installer.bundle(for: game, root: root).path, old.path)
        XCTAssertEqual(try contents(of: old), bundleBefore)
        XCTAssertEqual(try String(contentsOf: oldSave, encoding: .utf8), "old progress")
        XCTAssertFalse(fm.fileExists(atPath: Installer.translation(for: game, root: root).path))
        _ = try installer(game, toolkit).run(root: root)
        XCTAssertEqual(try String(contentsOf: newSave, encoding: .utf8), "native progress")
    }

    func testNothingIsMadeWhileTheOldVersionRuns() throws {
        let (game, root) = try dump()
        let old = try installer(game, rosetta()).run(root: root)
        let oldSave = try save("progress", in: game, root, .rosetta)
        let installer = try installer(game, native())
        installer.copyRuns = { $0.path == old.path }
        XCTAssertThrowsError(try installer.run(root: root)) { XCTAssertEqual(($0 as? CopyRuns)?.bundle.path, old.path) }
        XCTAssertEqual(Installer.bundle(for: game, root: root).path, old.path)
        XCTAssertFalse(fm.fileExists(atPath: Installer.dataFolder(for: game, root: root, kind: .native).path))
        XCTAssertFalse(fm.fileExists(atPath: Installer.translation(for: game, root: root).path), "refused before the translation")
        XCTAssertEqual(try String(contentsOf: oldSave, encoding: .utf8), "progress")
    }

    func testARunningProgramOfTheBundleIsFound() throws {
        let bundle = scratch.appendingPathComponent("Sleep.app")
        let program = bundle.appendingPathComponent("Contents/MacOS/eboot")
        try fm.createDirectory(at: program.deletingLastPathComponent(), withIntermediateDirectories: true)
        try fm.copyItem(at: URL(fileURLWithPath: "/bin/sleep"), to: program)
        let signing = Process()
        signing.executableURL = URL(fileURLWithPath: "/usr/bin/codesign")
        signing.arguments = ["--force", "--sign", "-", program.path]
        signing.standardError = FileHandle.nullDevice
        try signing.run()
        signing.waitUntilExit()
        XCTAssertFalse(NativeSaves.processes(in: bundle))
        let process = Process()
        process.executableURL = program
        process.arguments = ["30"]
        try process.run()
        defer { process.terminate() }
        XCTAssertTrue(NativeSaves.processes(in: bundle))
    }

    func testAStoppedTranslationGoesOnAndAnUnchangedOneIsReused() throws {
        let (game, root) = try dump()
        let toolkit = try native()
        let stop = toolkit.root.appendingPathComponent("stop")
        try Data().write(to: stop)
        XCTAssertThrowsError(try installer(game, toolkit).run(root: root))
        XCTAssertFalse(fm.fileExists(atPath: Installer.bundle(for: game, root: root).path))
        try fm.removeItem(at: stop)
        _ = try installer(game, toolkit).run(root: root)
        XCTAssertEqual(lines(toolkit, "made.txt"), ["discovery", "shard0", "shard1"])

        _ = try installer(game, toolkit).run(root: root)
        XCTAssertEqual(lines(toolkit, "steps.txt").suffix(1), ["prepare"])

        let update = try native("native-toolkit-2", version: "0.3.1-bbbbbbbbbbbb")
        _ = try installer(game, update).run(root: root)
        XCTAssertEqual(lines(update, "steps.txt"), ["prepare", "translate", "link"])
        XCTAssertEqual(lines(update, "made.txt"), [])

        _ = try dump("\u{7F}ELF another executable")
        _ = try installer(game, update).run(root: root)
        XCTAssertEqual(lines(update, "made.txt"), ["discovery", "shard0", "shard1"])
    }

    func update(_ number: Int, translator: String? = nil, output: String?) throws -> Toolkit {
        let toolkit = try native("native-toolkit-\(number)", version: "0.3.\(number)-bbbbbbbbbbbb")
        try Data((translator ?? "translator \(number)").utf8).write(to: toolkit.translator.appendingPathComponent("aps5-translator"))
        if let output { try Data(output.utf8).write(to: toolkit.translator.appendingPathComponent("output.txt")) }
        return toolkit
    }

    func keys(_ game: Game, _ root: URL) throws -> [Substring] {
        try String(contentsOf: Installer.translation(for: game, root: root).appendingPathComponent(Installer.translationKey), encoding: .utf8).split(separator: " ", maxSplits: 1)
    }

    static let everyPart = ["discovery", "shard0", "shard1"]

    func testOnlyAWellFormedOutputIsRead() {
        let (first, second) = (String(repeating: "a", count: 64), String(repeating: "0", count: 64))
        XCTAssertEqual(TranslatorOutput("output 1\n")?.version, "output 1")
        XCTAssertEqual(TranslatorOutput("output 1\n")?.formerly, [])
        XCTAssertEqual(TranslatorOutput("output 12\nformerly \(first)\nformerly \(second)\n")?.formerly, [first, second])
        XCTAssertEqual(TranslatorOutput("output 1+\(first)\n")?.version, "output 1+\(first)")
        XCTAssertEqual(TranslatorOutput("output 0+\(first)\n")?.version, "output 0+\(first)")
        for text in ["", "\n", "output 1", "output\n", "output 0\n", "output 01\n", "output -1\n", "output 1 \n", "output 1\n\n", "output 1\r\n", " output 1\n", "output 1+\n",
                     "output 1+\(first)0\n", "output 1+\(first.uppercased())\n", "output 1\nformerly\n", "output 1\nformerly \(first.dropLast())\n", "output 1\noutput 2\n",
                     "output 1+\(first)\nformerly \(second)\n", "formerly \(first)\noutput 1\n"] {
            XCTAssertNil(TranslatorOutput(text), text.debugDescription)
        }
    }

    func testTheSameOutputKeepsThePartsAndAnotherOneDoesNot() throws {
        let (game, root) = try dump()
        let checksum = String(repeating: "c", count: 64)
        func made(_ toolkit: Toolkit) throws -> [String] {
            _ = try installer(game, toolkit).run(root: root)
            XCTAssertEqual(lines(toolkit, "steps.txt"), ["prepare", "translate", "link"])
            return lines(toolkit, "made.txt")
        }
        XCTAssertEqual(try made(update(1, output: "output 1\n")), NativeTitleTests.everyPart)
        XCTAssertEqual(try keys(game, root).last, "output 1")
        XCTAssertEqual(try made(update(2, output: "output 1\n")), [])
        XCTAssertEqual(try made(update(3, output: "output 2\n")), NativeTitleTests.everyPart)
        XCTAssertEqual(try made(update(4, output: "output 2+\(checksum)\n")), NativeTitleTests.everyPart)
        XCTAssertEqual(try made(update(5, output: "output 2+\(checksum)\n")), [])
        XCTAssertEqual(try made(update(6, output: "output 2+\(checksum.dropLast())d\n")), NativeTitleTests.everyPart)
        XCTAssertEqual(try made(update(7, output: "output 2\n")), NativeTitleTests.everyPart)
        XCTAssertEqual(try made(update(8, translator: "same", output: nil)), NativeTitleTests.everyPart)
        XCTAssertEqual(try made(update(9, translator: "same", output: "another form\n")), [])
        XCTAssertEqual(try made(update(10, output: "another form\n")), NativeTitleTests.everyPart)
    }

    func run(_ game: Game, _ toolkit: Toolkit, _ root: URL, stopped: Bool = false) throws -> [Installer.Step] {
        let stop = toolkit.root.appendingPathComponent("stop")
        if stopped { try Data().write(to: stop) } else { try? fm.removeItem(at: stop) }
        for name in ["made.txt", "steps.txt"] { try? fm.removeItem(at: toolkit.root.appendingPathComponent(name)) }
        let steps = Locked<[Installer.Step]>([])
        let installer = try installer(game, toolkit) { step, _ in steps.withLock { if $0.last != step { $0.append(step) } } }
        if stopped { XCTAssertThrowsError(try installer.run(root: root)) } else { _ = try installer.run(root: root) }
        return steps.withLock { $0 }.filter { $0 == .translate || $0 == .link }
    }

    func parts(_ game: Game, _ root: URL) -> URL { Installer.translation(for: game, root: root).appendingPathComponent("objects") }

    func formerly(_ old: Toolkit) throws -> String {
        "output 1\nformerly \(String(repeating: "e", count: 64))\nformerly \(try old.translatorDigest())\n"
    }

    func makeOlder(_ game: Game, _ root: URL) throws {
        for name in [TranslatedParts.listName, Installer.translatorKey] {
            try fm.removeItem(at: Installer.translation(for: game, root: root).appendingPathComponent(name))
        }
    }

    func testAFormerTranslatorsPartsAreKeptAndLinkedAgain() throws {
        let (game, root) = try dump()
        let old = try update(1, output: nil)
        XCTAssertEqual(try run(game, old, root), [.translate])
        XCTAssertEqual(try keys(game, root).last.map(String.init), try old.translatorDigest())
        try makeOlder(game, root)
        let before = try contents(of: parts(game, root))

        let new = try update(2, output: formerly(old))
        let linker = new.nativeScript
        try Data(try String(contentsOf: linker, encoding: .utf8).replacingOccurrences(of: "native program", with: "linked by the new packager").utf8).write(to: linker)
        XCTAssertEqual(try run(game, new, root), [.link])
        XCTAssertEqual(lines(new, "steps.txt"), ["prepare", "translate", "link"])
        XCTAssertEqual(lines(new, "made.txt"), [])
        XCTAssertEqual(try contents(of: parts(game, root)), before)
        XCTAssertEqual(try String(contentsOf: Installer.bundle(for: game, root: root).appendingPathComponent("Contents/MacOS/eboot"), encoding: .utf8), "linked by the new packager")
        XCTAssertEqual(try keys(game, root).last, "output 1")

        let later = try update(3, output: "output 1\n")
        XCTAssertEqual(try run(game, later, root), [.link])
        XCTAssertEqual(lines(later, "made.txt"), [])
        XCTAssertEqual(try run(game, later, root), [], "nothing changed")
        XCTAssertEqual(lines(later, "steps.txt"), ["prepare"])
    }

    func testAnUnlistedTranslatorsPartsOrThoseOfOtherCodeAreTranslatedInFull() throws {
        let (game, root) = try dump()
        let (listed, unlisted) = (try update(1, output: nil), try update(2, output: nil))
        let new = try update(3, output: formerly(listed))
        _ = try run(game, unlisted, root)
        XCTAssertEqual(try run(game, new, root), [.translate])
        XCTAssertEqual(lines(new, "made.txt"), NativeTitleTests.everyPart)

        _ = try run(game, listed, root)
        _ = try dump("\u{7F}ELF another executable")
        XCTAssertEqual(try run(game, new, root), [.translate])
        XCTAssertEqual(lines(new, "made.txt"), NativeTitleTests.everyPart)
    }

    func testADamagedOrIncompleteSetIsNeverKept() throws {
        let (game, root) = try dump()
        let work = Installer.translation(for: game, root: root)
        let damages: [(String, Bool, (URL) throws -> Void)] = [
            ("missing", false, { try FileManager.default.removeItem(at: $0) }),
            ("empty", false, { try Data().write(to: $0) }),
            ("cut", false, { try Data(try Data(contentsOf: $0).dropLast(8)).write(to: $0) }),
            ("not an object", false, { try Data(repeating: 1, count: 400).write(to: $0) }),
            ("a changed byte", true, { var data = try Data(contentsOf: $0); data[210] ^= 1; try data.write(to: $0) }),
            ("never linked", false, { _ in try FileManager.default.removeItem(at: work.appendingPathComponent(Installer.linkKey)) }),
            ("no split", false, { _ in try FileManager.default.removeItem(at: work.appendingPathComponent("translation.json")) })
        ]
        for (index, (name, needsList, damage)) in damages.enumerated() {
            for listed in [false, true] where listed || !needsList {
                if name == "never linked" && listed { continue }
                let number = 10 + index * 4 + (listed ? 2 : 0)
                let old = try update(number, output: nil)
                _ = try run(game, old, root)
                if !listed { try makeOlder(game, root) }
                try damage(parts(game, root).appendingPathComponent("shard1.o"))
                let new = try update(number + 1, output: formerly(old))
                XCTAssertEqual(try run(game, new, root), [.translate], "\(name), listed: \(listed)")
                XCTAssertEqual(lines(new, "made.txt"), NativeTitleTests.everyPart, "\(name), listed: \(listed)")
            }
        }
    }

    func testOnlyTheSameTranslatorGoesOnWithAStoppedTranslation() throws {
        let (game, root) = try dump()
        let first = try update(1, output: "output 1\n")
        XCTAssertEqual(try run(game, first, root, stopped: true), [.translate])
        try Data("cut".utf8).write(to: parts(game, root).appendingPathComponent("shard0.o"))
        _ = try run(game, first, root, stopped: true)
        XCTAssertEqual(lines(first, "made.txt"), ["shard0"], "a damaged part is made again")

        let second = try update(2, output: "output 1\n")
        _ = try run(game, second, root, stopped: true)
        XCTAssertEqual(lines(second, "made.txt"), ["discovery", "shard0"], "another program starts anew")

        let old = try update(3, output: nil)
        _ = try run(game, old, root, stopped: true)
        let new = try update(4, output: formerly(old))
        XCTAssertEqual(try run(game, new, root), [.translate])
        XCTAssertEqual(lines(new, "made.txt"), NativeTitleTests.everyPart)
    }

    func testAStoppedLinkKeepsTheFinishedParts() throws {
        let (game, root) = try dump()
        let first = try update(1, output: "output 1\n")
        try fm.removeItem(at: first.callingTables)
        try Data("damaged".utf8).write(to: first.callingTables)
        let installer = try installer(game, first)
        XCTAssertThrowsError(try installer.run(root: root))
        let second = try update(2, output: "output 1\n")
        XCTAssertEqual(try run(game, second, root), [.link])
        XCTAssertEqual(lines(second, "made.txt"), [])
    }

    func testTheUpdatesFilesAreTranslatedAndAPatchThatDoesNotFitIsLeftOut() throws {
        var (game, root) = try dump()
        let update = scratch.appendingPathComponent("update")
        try fm.createDirectory(at: update, withIntermediateDirectories: true)
        try Data("\u{7F}ELF updated".utf8).write(to: update.appendingPathComponent("eboot.bin"))
        game.update = GameUpdate(folder: update, version: "1.1")
        let toolkit = try native()
        try Data().write(to: toolkit.root.appendingPathComponent("patch-skipped"))
        _ = try installer(game, toolkit).run(root: root)
        let work = Installer.translation(for: game, root: root)
        XCTAssertEqual(try String(contentsOf: work.appendingPathComponent("inputs/eboot.elf"), encoding: .utf8), "\u{7F}ELF updated")
        let listed = try JSONSerialization.jsonObject(with: Data(contentsOf: work.appendingPathComponent("title.json"))) as? [String: [String]]
        XCTAssertEqual(listed?["files"], ["eboot.bin", "sce_module/libgame.prx", "sce_sys/param.json"])
    }

    func testWithoutAppleSToolsItSaysSo() throws {
        let (game, root) = try dump()
        let installer = try installer(game, native())
        installer.nativeTools = { nil }
        XCTAssertThrowsError(try installer.run(root: root)) { XCTAssertEqual($0 as? ToolsMissing, ToolsMissing()) }
        XCTAssertNil(NativeTools.find(developer: scratch))
    }

    func testTheProgressCountsTheFinishedParts() {
        var progress = TranslationProgress()
        XCTAssertNil(progress.read("shard0 exit 0 | 1 s real"))
        XCTAssertEqual(progress.read("started 2026-12-23 22:00:00, at most 4 at once: discovery shard0 shard1 libgame"), 0)
        XCTAssertEqual(progress.read("discovery exit 0 | 3 s real 3 s cpu | peak 0.20 GB | done 22:00:03"), 0.25)
        XCTAssertNil(progress.read("shard0 exit 1 | 3 s real"))
        XCTAssertNil(progress.read("finished 22:00:09 after 9 s, all exit 0"))
        XCTAssertEqual(progress.read("started 2026-12-23 22:00:00, at most 4 at once: nothing left"), 1)
    }

    func testPausingStopsTheTranslatorsToo() throws {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/bin/sh")
        process.arguments = ["-c", "sleep 30 & sleep 30 & wait"]
        try process.run()
        defer { Installer.tree(of: process).reversed().forEach { kill($0, SIGKILL) } }
        let deadline = Date().addingTimeInterval(60)
        while Installer.tree(of: process).count < 3, Date() < deadline { usleep(20_000) }
        XCTAssertEqual(Installer.tree(of: process).count, 3)
    }

    func testJobsFitTheMac() {
        XCTAssertEqual(Installer.translationJobs(background: false, cores: 12, memory: 48 << 30), 4)
        XCTAssertEqual(Installer.translationJobs(background: true, cores: 12, memory: 48 << 30), 2)
        XCTAssertEqual(Installer.translationJobs(background: false, cores: 8, memory: 8 << 30), 1)
    }
}
