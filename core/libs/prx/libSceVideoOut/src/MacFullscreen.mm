#include "prx/libSceVideoOut/include/MacFullscreen.hpp"
#include "SDL_syswm.h"
#import <AppKit/AppKit.h>
#include <atomic>

static std::atomic<bool> menuRequest{false};

@interface AnyPS5FullscreenMenuTarget : NSObject
- (void)switchFullScreen:(id)sender;
@end

@implementation AnyPS5FullscreenMenuTarget
- (void)switchFullScreen:(id)sender {
    menuRequest.store(true);
}
@end

static NSWindow* CocoaWindow(SDL_Window* window) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (window == nullptr || SDL_GetWindowWMInfo(window, &info) != SDL_TRUE || info.subsystem != SDL_SYSWM_COCOA) return nil;
    return info.info.cocoa.window;
}

struct MacFullscreenWindow::State {
    NSWindow* window = nil;
    NSMutableArray* observers = nil;
    bool switching = false;
};

MacFullscreenWindow::MacFullscreenWindow(SDL_Window* window) : state(std::make_unique<State>()) {
    @autoreleasepool {
        state->window = CocoaWindow(window);
        if (state->window == nil) return;
        state->observers = [NSMutableArray array];
        State* const watched = state.get();
        const auto watch = [watched](NSString* name, bool switching, bool hideMenuBar) {
            id observer = [[NSNotificationCenter defaultCenter] addObserverForName:name object:watched->window queue:nil usingBlock:^(NSNotification*) {
                watched->switching = switching;
                if (hideMenuBar) [NSMenu setMenuBarVisible:NO];
            }];
            [watched->observers addObject:observer];
        };
        watch(NSWindowWillEnterFullScreenNotification, true, false);
        watch(NSWindowDidEnterFullScreenNotification, false, true);
        watch(NSWindowWillExitFullScreenNotification, true, false);
        watch(NSWindowDidExitFullScreenNotification, false, false);
        watch(@"NSWindowDidFailToEnterFullScreenNotification", false, false);
        watch(@"NSWindowDidFailToExitFullScreenNotification", false, false);
    }
}

MacFullscreenWindow::~MacFullscreenWindow() {
    @autoreleasepool {
        for (id observer in state->observers) [[NSNotificationCenter defaultCenter] removeObserver:observer];
    }
}

bool MacFullscreenWindow::Available() const {
    return state->window != nil;
}

bool MacFullscreenWindow::IsFullscreen() const {
    return (state->window.styleMask & NSWindowStyleMaskFullScreen) != 0;
}

bool MacFullscreenWindow::IsSwitching() const {
    return state->switching;
}

void MacFullscreenWindow::Switch() {
    @autoreleasepool {
        state->switching = true;
        state->window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
        [state->window toggleFullScreen:nil];
    }
}

void MacFullscreenWindow::StopWaiting() {
    state->switching = false;
}

void MacAdoptFullscreenMenuItem() {
    @autoreleasepool {
        static AnyPS5FullscreenMenuTarget* const target = [[AnyPS5FullscreenMenuTarget alloc] init];
        for (NSMenuItem* top in NSApp.mainMenu.itemArray) {
            for (NSMenuItem* item in top.submenu.itemArray) {
                if (item.action != @selector(toggleFullScreen:)) continue;
                item.target = target;
                item.action = @selector(switchFullScreen:);
                item.keyEquivalent = @"f";
                item.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;
            }
        }
    }
}

bool MacTakeFullscreenMenuRequest() {
    return menuRequest.exchange(false);
}
