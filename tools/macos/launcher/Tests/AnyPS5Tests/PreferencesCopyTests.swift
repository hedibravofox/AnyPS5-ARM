@testable import AnyPS5
import AnyPS5Core
import XCTest

final class PreferencesCopyTests: XCTestCase {
    private var folder: URL!
    private var copy: URL { folder.appendingPathComponent("Settings/launcher.json") }
    private var unreadable: URL { folder.appendingPathComponent("Settings/launcher.unreadable.json") }

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("settings-copy-\(UUID().uuidString)")
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: folder)
    }

    private func saved(name: String) throws -> Data {
        var preferences = Preferences()
        preferences.onboarded = true
        preferences.profileName = name
        return try XCTUnwrap(preferences.encoded())
    }

    func testWithoutSettingsAndWithoutACopyItIsAFirstStart() {
        XCTAssertFalse(Preferences.load(nil, copy: copy).onboarded)
        XCTAssertFalse(FileManager.default.fileExists(atPath: unreadable.path))
    }

    func testRemovedSettingsComeBackFromTheCopy() throws {
        Preferences.write(try saved(name: "Robin"), to: copy)
        let loaded = Preferences.load(nil, copy: copy)
        XCTAssertTrue(loaded.onboarded)
        XCTAssertEqual(loaded.profileName, "Robin")
        XCTAssertEqual(try FileManager.default.attributesOfItem(atPath: copy.path)[.posixPermissions] as? Int, 0o600)
    }

    func testReadableSettingsComeBeforeTheCopy() throws {
        Preferences.write(try saved(name: "Older"), to: copy)
        XCTAssertEqual(Preferences.load(try saved(name: "Newer"), copy: copy).profileName, "Newer")
    }

    func testReadableSettingsMakeTheFirstCopy() throws {
        let data = try saved(name: "Robin")
        XCTAssertEqual(Preferences.load(data, copy: copy).profileName, "Robin")
        XCTAssertEqual(try Data(contentsOf: copy), data)
    }

    func testUnreadableSettingsAreKeptAndTheCopyIsUsed() throws {
        Preferences.write(try saved(name: "Robin"), to: copy)
        let broken = Data(#"{"onboarded":"yes"}"#.utf8)
        XCTAssertEqual(Preferences.load(broken, copy: copy).profileName, "Robin")
        XCTAssertEqual(try Data(contentsOf: unreadable), broken)
    }
}
