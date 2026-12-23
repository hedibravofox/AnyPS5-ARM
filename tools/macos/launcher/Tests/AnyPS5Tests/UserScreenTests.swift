@testable import AnyPS5
@testable import AnyPS5Core
import AppKit
import XCTest

@MainActor
final class UserScreenTests: XCTestCase {
    override func tearDown() async throws { await MainActor.run { UserScreen.receiver = nil } }

    private var panels: Int { NSApp.windows.filter { $0 is NSPanel && $0.isVisible }.count }

    func testATestRunShowsAndPlaysNothing() throws {
        XCTAssertFalse(UserScreen.live)
        let model = try LauncherFixture.model()
        let game = try XCTUnwrap(model.games.first)
        let before = panels
        var asked: [UserScreen.Event] = []
        UserScreen.receiver = { asked.append($0) }
        TrophyBanner.shared.notice("title", detail: "detail", symbol: "bell", sounds: true)
        FamilyNotice.shared.show(closesAt: nil, sounds: true)
        XCTAssertNil(StartCoverPanel.make(game: game, accent: .white, window: .null))
        XCTAssertEqual(NSAlert().ask(), .cancel)
        XCTAssertEqual(NSOpenPanel().ask(), .cancel)
        let page = try XCTUnwrap(URL(string: "https://example.invalid/"))
        UserScreen.open(page)
        UserScreen.activate()
        XCTAssertEqual(asked, [.notice(title: "title", detail: "detail"), .panel("family"), .panel("start"), .question, .question, .link(page), .activation])
        let enabled = Sounds.shared.enabled
        defer { Sounds.shared.enabled = enabled }
        Sounds.shared.enabled = true
        asked = []
        Sounds.shared.play(.select)
        XCTAssertEqual(asked, [.sound(.select)])
        XCTAssertEqual(panels, before)
    }

    func testNothingReachesTheScreenAnotherWay() throws {
        let sources = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Sources/AnyPS5")
        let guarded: [String: Int] = ["TrophyBanner.swift": 1, "FamilyGate.swift": 1, "Calls.swift": 1, "Broadcaster.swift": 1, "StartCover.swift": 1]
        for name in try FileManager.default.contentsOfDirectory(atPath: sources.path) where name.hasSuffix(".swift") {
            let text = try String(contentsOf: sources.appendingPathComponent(name), encoding: .utf8)
            func count(_ call: String) -> Int { text.components(separatedBy: call).count - 1 }
            XCTAssertEqual(count("orderFrontRegardless()"), guarded[name] ?? 0, name)
            if name == "UserScreen.swift" || name == "AnyPS5App.swift" { continue }
            for call in [".runModal()", "NSWorkspace.shared.open(", "NSApp.activate("] { XCTAssertEqual(count(call), 0, "\(name): \(call)") }
        }
    }
}
