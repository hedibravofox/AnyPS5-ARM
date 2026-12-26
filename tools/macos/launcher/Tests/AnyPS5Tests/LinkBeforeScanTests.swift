@testable import AnyPS5
@testable import AnyPS5Core
import XCTest

@MainActor
final class LinkBeforeScanTests: XCTestCase {
    private func model() throws -> AppModel {
        _ = NSApplication.shared
        T.texts = T.load([T.sourceFolder])
        let root = try LauncherFixture.folder(games: 3)
        addTeardownBlock { try? FileManager.default.removeItem(at: root) }
        var preferences = Preferences()
        preferences.onboarded = true
        preferences.sounds = false
        preferences.prepareNewGames = false
        preferences.libraryFolders = [root.path]
        return AppModel(preferences: preferences)
    }

    private func scanned(_ model: AppModel) async throws {
        for _ in 0..<1200 where model.scanning { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertFalse(model.scanning)
        XCTAssertEqual(model.games.count, 3)
    }

    func testAGameLinkWaitsForTheFirstScan() async throws {
        let model = try model()
        model.rescan()
        XCTAssertTrue(model.scanning)
        model.open([DeepLink.game("PPSA00003").url])
        XCTAssertNil(model.toast)
        try await scanned(model)
        XCTAssertEqual(model.selectedGame?.titleID, "PPSA00003")
        XCTAssertNil(model.toast)
    }

    func testALinkToAGameThatIsNotThereIsAnsweredOnceAfterTheScan() async throws {
        let model = try model()
        model.rescan()
        model.open([DeepLink.play("PPSA09999").url])
        XCTAssertNil(model.toast)
        try await scanned(model)
        XCTAssertEqual(model.toast?.text, T.format(.linkNoGame, "PPSA09999"))
        model.toast = nil
        model.followWaitingLinks()
        XCTAssertNil(model.toast)
    }

    func testPlayAtStartUnlocksTheGame() async throws {
        let model = try model()
        let toolkit = FileManager.default.temporaryDirectory.appendingPathComponent("link-toolkit-\(UUID().uuidString)")
        addTeardownBlock { try? FileManager.default.removeItem(at: toolkit) }
        for folder in ["libs", "patches"] { try FileManager.default.createDirectory(at: toolkit.appendingPathComponent(folder), withIntermediateDirectories: true) }
        try Data("0.3.0-aaaaaaaaaaaa\n".utf8).write(to: toolkit.appendingPathComponent("version.txt"))
        model.builtInToolkit = Toolkit(root: toolkit)
        var started: [String] = []
        model.unlockStarter = { game, done in
            started.append(game.titleID)
            return UnlockPauseTests.FakeUnlock(done: done)
        }
        model.rescan()
        model.open([DeepLink.play("PPSA00002").url])
        XCTAssertEqual(started, [])
        try await scanned(model)
        XCTAssertEqual(started, ["PPSA00002"])
    }
}
