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
    }
}
