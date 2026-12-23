@testable import AnyPS5
import AnyPS5Core
import XCTest

@MainActor
final class UpdatesOffTests: XCTestCase {
    func rows(_ model: AppModel, _ id: String) throws -> [String] {
        model.open(.settings)
        return try XCTUnwrap(model.panelCategories().first { $0.id == id }, "no category \(id)").rows.map(\.id)
    }

    func testNoScreenOffersAnUpdateOrAnEngineDownload() throws {
        let model = try LauncherFixture.model()
        let entry = EngineCatalogue.Entry(release: "0.2.17-arm", tag: "v0.2.17-arm", title: "Engine", summary: "", date: Date(), page: URL(string: "https://example.com")!,
                                          download: URL(string: "https://example.com/a.zip")!, size: 1, digest: nil, prerelease: false)
        model.engineCatalogue = [entry]
        let about = try rows(model, "about")
        XCTAssertTrue(about.contains("updatesOff"))
        XCTAssertTrue(Set(about).isDisjoint(with: ["channel", "update", "checkForUpdates", "whatsNew"]), "\(about)")
        let engine = try rows(model, "engine")
        XCTAssertTrue(engine.contains("engineFolder"))
        XCTAssertFalse(engine.contains { $0.hasPrefix("engineGet-") || $0 == "engineRefresh" || $0 == "engineAvailable" }, "\(engine)")
        for category in model.panelCategories() { XCTAssertFalse(category.rows.contains { $0.id == "checkUpdates" }, category.id) }
    }

    func testAskingForAnUpdateStartsNoCheck() throws {
        let model = try LauncherFixture.model()
        model.checkForUpdatesNow()
        model.lookUpUpdateQuietly()
        XCTAssertFalse(model.checkingUpdates)
        model.setUpdateChannel(.nightly)
        XCTAssertFalse(model.checkingUpdates)
        model.refreshEngines(told: true)
        XCTAssertFalse(model.checkingEngines)
    }

    func testARetiredLauncherOffersNoDownload() throws {
        let model = try LauncherFixture.model()
        model.clientTooOld(TogetherClientTooOld(minimum: "9.0.0", current: "0.2.13", downloadUrl: URL(string: "https://example.com/download")))
        XCTAssertEqual(model.updateRequiredRows().map(\.id), ["required-why", "required-later"])
    }
}
