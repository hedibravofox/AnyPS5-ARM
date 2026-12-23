import Foundation

/// The texts of the crash report and detailed logging, from the language files (l10n);
/// kept apart from `T` like `TE`. `TC.text(.key)` reads the launcher's current language.
enum TC {
    static func text(_ key: Key) -> String { T.string(key.rawValue) }

    static func format(_ key: Key, _ arguments: CVarArg...) -> String {
        String(format: text(key), arguments: arguments)
    }

    enum Key: String, CaseIterable {
        case reportStopped, reportLastSession, reportReading, reportKicker
        case reportExport, reportShowLog
        case reportCopy, reportCopyDetail, reportCopied, unlockError, unlockErrorCopy, unlockErrorCopied
        case reportPlayTraced, reportPlayTracedDetail
        case reportPlayGoInstalled = "reportPlayGoInstalledMac", reportPlayGoInstalledDetail = "reportPlayGoInstalledDetailMac"
        case reportLogTail, reportNoLog, reportFactMac, reportFactEngine, reportFactSession, reportFactLogging, reportFactCrash
        case reportCrashNone, reportOn, reportRan, reportNoWindow, reportNormal
        case reportSaved = "reportSavedTo", reportSaveFailed
        case traceTitle, traceDetail, traceOnNotice, traceOnNoticeDetail
        case lastSessionReport, lastSessionReportDetail
        case diagnosisAborted, diagnosisExited
        case launcherReportWhen, launcherReportCrash, launcherReportHang, launcherReportHangEnded
        case launcherReportSave, launcherReportSaveDetail, launcherReportLater, launcherReportLaterDetail
    }
}
