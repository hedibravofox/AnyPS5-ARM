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
    import json, os, pathlib, sys, time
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
        left = [name for name in ("discovery", "shard0", "shard1") if not (objects / name).exists()]
        print("started now, at most 4 at once: " + (" ".join(left) or "nothing left"), flush=True)
        for name in left:
            if name == "shard1" and (here / "stop").exists():
                print("shard1 exit 1 | 1 s real", flush=True)
                sys.exit(1)
            (objects / name).write_text(name)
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
