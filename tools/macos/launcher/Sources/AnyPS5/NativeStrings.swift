import Foundation

enum TNative {
    static func text(_ key: Key) -> String { T.string(key.rawValue) }

    static func format(_ key: Key, _ arguments: CVarArg...) -> String {
        String(format: text(key), arguments: arguments)
    }

    enum Key: String, CaseIterable {
        case installDetail = "nativeInstallDetail"
        case stepTranslate = "nativeStepTranslate", stepLink = "nativeStepLink"
        case playOlder = "nativePlayOlder", playOlderDetail = "nativePlayOlderDetail"
        case savesStay = "nativeSavesStay", savesStayDetail = "nativeSavesStayDetail"
        case closeFirst = "nativeCloseFirst", toolsMissing = "nativeToolsMissing"
        case noGitEngine = "nativeNoGitEngine", noGitEngineDetail = "nativeNoGitEngineDetail"
    }
}
