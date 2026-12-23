import Foundation

public enum ReleaseSource {
    public static let repository: String? = nil

    static func releases(of repository: String, count: Int) -> URL? {
        URL(string: "https://api.github.com/repos/\(repository)/releases?per_page=\(count)")
    }

    static func latest(of repository: String) -> URL? {
        URL(string: "https://api.github.com/repos/\(repository)/releases/latest")
    }
}
