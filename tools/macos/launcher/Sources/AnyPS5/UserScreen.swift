import AnyPS5Core
import AppKit

@MainActor
enum UserScreen {
    enum Event: Equatable {
        case notice(title: String, detail: String)
        case trophy(String)
        case level
        case panel(String)
        case sound(SoundCue)
        case music(String)
        case question
        case link(URL)
        case program(String)
        case activation
    }

    static var live = false
    static var receiver: ((Event) -> Void)?

    static func allows(_ event: Event) -> Bool {
        receiver?(event)
        return live
    }

    static func open(_ url: URL) {
        if allows(.link(url)) { NSWorkspace.shared.open(url) }
    }

    static func activate() {
        if allows(.activation) { NSApp.activate(ignoringOtherApps: true) }
    }
}

extension NSAlert {
    @MainActor func ask() -> NSApplication.ModalResponse { UserScreen.allows(.question) ? runModal() : .cancel }
}

extension NSSavePanel {
    @MainActor func ask() -> NSApplication.ModalResponse { UserScreen.allows(.question) ? runModal() : .cancel }
}
