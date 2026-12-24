import Foundation

enum TNative {
    static func text(_ key: Key) -> String { T.string(key.rawValue) }

    static func format(_ key: Key, _ arguments: CVarArg...) -> String {
        String(format: text(key), arguments: arguments)
    }

    enum Key: String, CaseIterable {
        case makeNative = "nativeMake", makeNativeDetail = "nativeMakeDetail"
        case savesStay = "nativeSavesStay", savesStayDetail = "nativeSavesStayDetail"
        case closeFirst = "nativeCloseFirst", toolsMissing = "nativeToolsMissing"
        case olderEngine = "nativeOlderEngine"
        case useNative = "nativeUseEngine", useNativeDetail = "nativeUseEngineDetail"
        case usesNative = "nativeEngineUsed"
        case noGitEngine = "nativeNoGitEngine", noGitEngineDetail = "nativeNoGitEngineDetail"
    }
}
