@testable import AnyPS5
import AnyPS5Core
import XCTest

@MainActor
final class LauncherReportTests: XCTestCase {
    var opened: [URL] = []
    var shown: [URL] = []
    var forgotten = 0
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("launcher-reports-\(UUID().uuidString)")

    override func tearDown() {
        try? FileManager.default.removeItem(at: folder)
    }

    func model() throws -> AppModel {
        let model = try LauncherFixture.model()
        model.openLink = { [weak self] in self?.opened.append($0) }
        model.showFile = { [weak self] in self?.shown.append($0) }
        model.launcherReportFolder = folder
        return model
    }

    func found(_ model: AppModel, _ problem: LauncherProblem) async {
        model.launcherProblemFound(problem) { [weak self] in self?.forgotten += 1 }
        let end = Date().addingTimeInterval(60)
        while model.launcherReport?.report == nil && Date() < end { try? await Task.sleep(for: .milliseconds(10)) }
        try? await Task.sleep(for: .milliseconds(20))
    }

    let crash = LauncherProblem(kind: .crash, at: Date(), version: "0.2.26", platform: "macOS", error: "Fatal signal SIGSEGV (a bad memory access)")

    func testAReportThatCannotBeWrittenStaysToBeSavedAgain() async throws {
        let model = try model()
        await found(model, crash)
        try Data().write(to: folder)
        XCTAssertTrue(model.handle(.select))
        XCTAssertEqual(shown, [])
        XCTAssertEqual(forgotten, 0)
        XCTAssertNotNil(model.launcherReport)
        XCTAssertEqual(model.overlay, .launcherReport)
        try FileManager.default.removeItem(at: folder)
        XCTAssertTrue(model.handle(.select))
        XCTAssertEqual(shown.count, 1)
        XCTAssertEqual(forgotten, 1)
        XCTAssertNil(model.launcherReport)
    }

    func testAfterACrashSaveReportKeepsAFileInOneStep() async throws {
        let model = try model()
        await found(model, crash)
        XCTAssertEqual(model.overlay, .launcherReport)
        XCTAssertEqual(model.menuIndex, 0, "Save Report first")
        XCTAssertEqual(model.launcherReport?.headline, "AnyPS5 for Mac closed unexpectedly")
        XCTAssertFalse(FileManager.default.fileExists(atPath: folder.path), "nothing is written before the user presses it")
        XCTAssertTrue(model.handle(.select))
        XCTAssertEqual(opened, [], "no page opens")
        let file = try XCTUnwrap(shown.first)
        XCTAssertEqual(shown.count, 1)
        XCTAssertEqual(file.deletingLastPathComponent().path, folder.path)
        XCTAssertTrue(try String(contentsOf: file, encoding: .utf8).contains("SIGSEGV"))
        XCTAssertNil(model.overlay)
        XCTAssertEqual(forgotten, 1, "not offered again")
    }

    func testAReportThatCannotBeSavedIsKept() async throws {
        let model = try model()
        try Data().write(to: folder)
        await found(model, crash)
        XCTAssertTrue(model.handle(.select))
        XCTAssertEqual(shown, [])
        XCTAssertEqual(forgotten, 0)
        XCTAssertEqual(model.overlay, .launcherReport)
        XCTAssertNotNil(model.launcherReport)
    }

    func testAStallShowsItsLength() async throws {
        let model = try model()
        await found(model, LauncherProblem(kind: .hang, at: Date(), version: "0.2.26", platform: "macOS", stalledMs: 12_300, recovered: true))
        XCTAssertEqual(model.launcherReport?.headline, "AnyPS5 for Mac froze for 12 seconds")
        let stuck = try self.model()
        await found(stuck, LauncherProblem(kind: .hang, at: Date(), version: "0.2.26", platform: "macOS", stalledMs: 6_000))
        XCTAssertEqual(stuck.launcherReport?.headline, "AnyPS5 for Mac froze and was closed")
    }

    func testNotNowPutsItAsideAndEscJustCloses() async throws {
        let model = try model()
        await found(model, crash)
        XCTAssertTrue(model.handle(.down))
        XCTAssertTrue(model.handle(.select))
        XCTAssertNil(model.overlay)
        XCTAssertEqual(forgotten, 1)
        XCTAssertEqual(opened, [])
        let other = try self.model()
        await found(other, crash)
        XCTAssertTrue(other.handle(.back))
        XCTAssertNil(other.overlay)
        XCTAssertEqual(forgotten, 1, "Esc keeps it for the next start")
        XCTAssertEqual(opened, [])
    }

    func testNothingIsOfferedOverAScreenTheUserOpened() async throws {
        let model = try model()
        model.open(.settings)
        await found(model, crash)
        XCTAssertEqual(model.overlay, .settings)
        model.closeOverlay()
        let end = Date().addingTimeInterval(60)
        while model.overlay == nil && Date() < end { try? await Task.sleep(for: .milliseconds(10)) }
        XCTAssertEqual(model.overlay, .launcherReport, "once the home screen is free")
        XCTAssertTrue(model.handle(.back))
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertNil(model.overlay, "offered once a run")
    }
}
