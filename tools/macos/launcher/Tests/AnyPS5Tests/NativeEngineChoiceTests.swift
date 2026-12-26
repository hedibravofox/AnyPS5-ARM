@testable import AnyPS5
@testable import AnyPS5Core
import XCTest

@MainActor
final class NativeEngineChoiceTests: XCTestCase {
    private final class StoppedUnlock: UnlockWork {
        func pause() {}
        func resume() {}
        func cancel() {}
    }

    private func toolkit(native: Bool, version: String) throws -> Toolkit {
        let fileManager = FileManager.default
        let root = fileManager.temporaryDirectory.appendingPathComponent("engine-choice-\(UUID().uuidString)")
        addTeardownBlock { try? fileManager.removeItem(at: root) }
        for folder in ["libs", "patches", "translator", "scripts"] { try fileManager.createDirectory(at: root.appendingPathComponent(folder), withIntermediateDirectories: true) }
        try Data((version + "\n").utf8).write(to: root.appendingPathComponent("version.txt"))
        for program in ["relinker"] + (native ? ["translator/aps5-translator"] : []) {
            try Data().write(to: root.appendingPathComponent(program))
            try fileManager.setAttributes([.posixPermissions: 0o755], ofItemAtPath: root.appendingPathComponent(program).path)
        }
        if native { for file in ["host_abi.c", "scripts/package_native_title.py"] { try Data().write(to: root.appendingPathComponent(file)) } }
        return Toolkit(root: root)
    }

    private func checkout() throws -> URL {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("checkout-\(UUID().uuidString)")
        addTeardownBlock { try? FileManager.default.removeItem(at: root) }
        for folder in ["core/relinker", "core/libs", "tools/macos/patches", ".git"] { try FileManager.default.createDirectory(at: root.appendingPathComponent(folder), withIntermediateDirectories: true) }
        try Data().write(to: root.appendingPathComponent("CMakeLists.txt"))
        return root
    }

    private func model(builtInNative: Bool = true, customNative: Bool = false, configure: (inout Preferences) -> Void = { _ in }) throws -> AppModel {
        let model = try LauncherFixture.model(games: 1) { preferences in
            preferences.engine = "custom"
            configure(&preferences)
        }
        model.builtInToolkit = try toolkit(native: builtInNative, version: "0.3.0-aaaaaaaaaaaa")
        model.customToolkit = try toolkit(native: customNative, version: "0.2.43-bbbbbbbbbbbb")
        return model
    }

    private func rows(_ model: AppModel) -> [PanelRow] { model.engineRows() }

    private func defaultChoices(_ model: AppModel) throws -> (names: [String], selected: Int) {
        let row = try XCTUnwrap(rows(model).first { $0.id == "engineDefault" })
        var found: (names: [String], selected: Int)?
        if case .choice(let options, let selected, _) = row.kind { found = (options, selected) }
        return try XCTUnwrap(found)
    }

    func testTheNativeEngineIsTheDefaultWhenAnOlderOneWasChosen() throws {
        let model = try model()
        let game = try XCTUnwrap(model.games.first)
        XCTAssertEqual(model.toolkit(for: game)?.kind, .native)
        XCTAssertEqual(model.defaultEngine, .builtIn)
        XCTAssertEqual(model.preferences.engine, "custom")
        let choices = try defaultChoices(model)
        XCTAssertEqual(choices.names, [model.engineName(.builtIn)])
        XCTAssertEqual(choices.selected, 0)
    }

    func testAGamesOwnOlderEngineStaysChosen() throws {
        let model = try model()
        let game = try XCTUnwrap(model.games.first)
        model.update(game) { $0.engine = "custom" }
        XCTAssertEqual(model.toolkit(for: game)?.kind, .rosetta)
    }

    func testANativeFolderOrAnOlderAppKeepsTheChosenDefault() throws {
        for model in [try model(customNative: true), try model(builtInNative: false)] {
            XCTAssertEqual(model.defaultEngine, .custom)
            XCTAssertEqual(try defaultChoices(model).selected, 1)
        }
    }

    private func installOlderCopy(of game: Game, in model: AppModel, toolkit: String = "0.2.43-bbbbbbbbbbbb") throws {
        let root = try XCTUnwrap(model.root(of: game))
        let bundle = Installer.bundle(for: game, root: root, kind: .rosetta)
        let resources = bundle.appendingPathComponent("Contents/Resources")
        try FileManager.default.createDirectory(at: resources, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: bundle.appendingPathComponent("Contents/MacOS"), withIntermediateDirectories: true)
        try Data().write(to: bundle.appendingPathComponent("Contents/MacOS/eboot"))
        let encoder = JSONEncoder()
        encoder.dateEncodingStrategy = .iso8601
        try encoder.encode(InstallRecord(source: game.folder.path, titleID: game.titleID, toolkit: toolkit, date: Date())).write(to: resources.appendingPathComponent("anyps5-install.json"))
        model.preview(games: model.games, root: root)
    }

    func testAnInstalledOlderGameOffersItsNativeVersionWhateverEngineIsChosen() throws {
        let model = try model()
        let game = try XCTUnwrap(model.games.first)
        XCTAssertFalse(model.canMakeNative(game))
        try installOlderCopy(of: game, in: model)
        XCTAssertTrue(model.canMakeNative(game))
        XCTAssertEqual(model.state(of: game), .installed(outdated: false))
    }

    func testTheMainButtonInstallsAnOlderGameAndTheOlderCopyStaysPlayable() throws {
        let model = try model()
        let game = try XCTUnwrap(model.games.first)
        try installOlderCopy(of: game, in: model)
        model.update(game) { $0.engine = "custom" }
        var started: [String] = []
        model.unlockStarter = { game, _ in
            started.append(game.id)
            return StoppedUnlock()
        }
        XCTAssertTrue(model.canPlayOlder(game, .installed(outdated: false)))
        XCTAssertTrue(model.canPlayOlder(game, .failed("x")))
        XCTAssertFalse(model.canPlayOlder(game, .queued))
        model.primaryAction(game)
        XCTAssertEqual(started, [game.id])
        XCTAssertEqual(model.toolkit(for: game)?.kind, .native)
        XCTAssertNil(model.starting)
    }

    private func settingsRowIDs(_ model: AppModel) -> [String] {
        model.open(.settings)
        return model.panelCategories().flatMap(\.rows).map(\.id)
    }

    func testAnOlderGameWithoutRosettaSaysHowToGoOnAndDoesNotStart() throws {
        let saved = T.language
        defer { T.language = saved }
        T.language = .english
        let model = try model()
        let game = try XCTUnwrap(model.games.first)
        try installOlderCopy(of: game, in: model)
        model.rosettaInstalled = { false }
        for asItIs in [false, true] {
            model.toast = nil
            model.play(game, asItIs: asItIs)
            XCTAssertEqual(model.toast?.text, "\(game.name) was made with the older engine and needs Rosetta, which this Mac does not have. Choose Install to make its native version.")
            XCTAssertNil(model.starting)
            XCTAssertFalse(settingsRowIDs(model).contains("rosetta"))
        }
        XCTAssertTrue(model.canMakeNative(game))
    }

    func testAnOlderGameWithRosettaGoesOnToItsRebuild() throws {
        let model = try model()
        let game = try XCTUnwrap(model.games.first)
        try installOlderCopy(of: game, in: model, toolkit: "0.2.42-cccccccccccc")
        model.rosettaInstalled = { true }
        XCTAssertFalse(model.needsRebuild(game))
        model.update(game) { $0.engine = "custom" }
        XCTAssertTrue(model.needsRebuild(game))
        model.play(game)
        XCTAssertFalse(model.rosettaMissing)
        XCTAssertTrue(settingsRowIDs(model).contains("rosetta"))
        XCTAssertEqual(model.toast?.text, PT.format(.rebuildingFirst, game.name))
    }

    func testUpdateFromGitRestsWhileTheAppsEngineIsNative() throws {
        let folder = try checkout()
        let choose: (inout Preferences) -> Void = { $0.engineCheckout = folder.path; $0.engineGitBeforePlay = true }
        let native = try model(configure: choose)
        XCTAssertNotNil(native.engineCheckout)
        XCTAssertEqual(native.engineGitRows().map(\.id), ["engineGitOff"])
        XCTAssertFalse(native.updatesBeforePlay)
        native.updateEngineFromGit()
        XCTAssertNil(native.engineGit.step)
        XCTAssertTrue(rows(native).contains { $0.id == "engineFolderReset" })
        let older = try model(builtInNative: false, configure: choose)
        XCTAssertTrue(older.engineGitRows().contains { $0.id == "engineGitUpdate" })
        XCTAssertTrue(older.updatesBeforePlay)
    }
}
