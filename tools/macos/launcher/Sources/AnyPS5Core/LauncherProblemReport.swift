import Foundation

public struct LauncherProblemReport: Sendable {
    public struct Field: Sendable, Equatable {
        public let id: String
        public let label: String
        public let value: String
    }

    public let title: String
    public let fields: [Field]
    public let fileName: String

    public static var defaultFolder: URL { GameLog.folder.appendingPathComponent("Reports") }

    public var text: String {
        ([title] + fields.map { "\n\($0.label)\n\($0.value)" }).joined(separator: "\n") + "\n"
    }

    public init(_ problem: LauncherProblem, system: SystemInfo, privacy: ReportPrivacy) {
        let formatter = ISO8601DateFormatter()
        let at = String(formatter.string(from: problem.at).prefix(19)).replacingOccurrences(of: "T", with: " ")
        let seconds = Int(problem.stalledFor ?? 0)
        let title: String, what: String
        switch problem.kind {
        case .crash:
            title = "Launcher crash"
            what = "The launcher closed without being quit (a crash, or Force Quit). Last seen alive \(at) UTC."
        case .hang where problem.recovered == true:
            title = "Launcher stopped responding (\(seconds)s)"
            what = Self.stallRecovered(seconds: seconds, at: at)
        case .hang:
            title = "Launcher stopped responding (\(seconds)s+, never recovered)"
            what = Self.stallNeverRecovered(seconds: seconds, at: at)
        }
        let error = problem.error.map(privacy.clean) ?? "None caught."
        let lines = problem.lines.map(privacy.clean)
        let thread = (problem.thread ?? []).map(privacy.clean)
        var fields = [
            Field(id: "what", label: "What happened", value: what),
            Field(id: "system", label: "System", value: privacy.clean(system.line)),
            Field(id: "versions", label: "Version", value: privacy.clean("Launcher \(problem.version) (\(problem.platform))")),
        ]
        if problem.kind == .hang {
            fields.append(Field(id: "thread", label: Self.threadLabel, value: thread.isEmpty ? Self.threadNone : thread.joined(separator: "\n")))
        }
        fields += [
            Field(id: "error", label: "Uncaught error", value: error),
            Field(id: "log", label: "Last seconds", value: lines.isEmpty ? "(none kept)" : lines.joined(separator: "\n")),
        ]
        self.title = title
        self.fields = fields
        fileName = "AnyPS5-launcher-" + at.replacingOccurrences(of: " ", with: "-").replacingOccurrences(of: ":", with: "") + ".txt"
    }

    @discardableResult
    public func write(in folder: URL) throws -> URL {
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let file = folder.appendingPathComponent(fileName)
        try Data(text.utf8).write(to: file, options: .atomic)
        return file
    }

    static func stallRecovered(seconds: Int, at: String) -> String {
        "The interface did not answer for \(seconds) s from \(at) UTC, then recovered by itself."
    }

    static func stallNeverRecovered(seconds: Int, at: String) -> String {
        "The interface stopped answering at \(at) UTC and had not recovered \(seconds) s later, when the watchdog last looked before the launcher was closed."
    }

    static let threadLabel = "Interface thread while stuck"
    static let threadNone = "Not sampled."
}
