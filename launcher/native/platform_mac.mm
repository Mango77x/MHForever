#include "platform.hpp"

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <cstdio>

extern const unsigned char kAppIconPng[];
extern const std::size_t kAppIconPngSize;

namespace mhf::launcher::platform {

namespace {

NSString *text(const std::string &value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
}

std::optional<std::filesystem::path> selected_path(NSSavePanel *panel) {
    if ([panel runModal] != NSModalResponseOK) return std::nullopt;
    if (const char *name = panel.URL.fileSystemRepresentation) return std::filesystem::path(name);
    return std::nullopt;
}

NSMenuItem *add(NSMenu *menu, NSString *title, SEL action, NSString *key,
                NSEventModifierFlags modifiers = NSEventModifierFlagCommand) {
    NSMenuItem *item = [menu addItemWithTitle:title action:action keyEquivalent:key];
    item.keyEquivalentModifierMask = modifiers;
    return item;
}

NSMenu *submenu(NSMenu *bar, NSString *title) {
    NSMenu *menu = [[NSMenu alloc] initWithTitle:title];
    [bar addItemWithTitle:title action:nil keyEquivalent:@""].submenu = menu;
    return menu;
}

// macOS sends Cmd+Q, Cmd+W, Cmd+C, Cmd+V... through the menu bar: without one they do nothing, in the page either.
void make_menu_bar(NSWindow *window) {
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenu *app = submenu(bar, @"MHForever");
    add(app, @"Hide MHForever", @selector(hide:), @"h");
    add(app, @"Hide Others", @selector(hideOtherApplications:), @"h", NSEventModifierFlagCommand | NSEventModifierFlagOption);
    add(app, @"Show All", @selector(unhideAllApplications:), @"");
    [app addItem:[NSMenuItem separatorItem]];
    // Quit closes the window, so that webview_run returns and main ends in order: terminate: would exit at once. The
    // window is its target because a minimized one is not in the responder chain.
    add(app, @"Quit MHForever", @selector(performClose:), @"q").target = window;
    NSMenu *edit = submenu(bar, @"Edit");
    add(edit, @"Undo", @selector(undo:), @"z");
    add(edit, @"Redo", @selector(redo:), @"z", NSEventModifierFlagCommand | NSEventModifierFlagShift);
    [edit addItem:[NSMenuItem separatorItem]];
    add(edit, @"Cut", @selector(cut:), @"x");
    add(edit, @"Copy", @selector(copy:), @"c");
    add(edit, @"Paste", @selector(paste:), @"v");
    add(edit, @"Select All", @selector(selectAll:), @"a");
    NSMenu *windows = submenu(bar, @"Window");
    add(windows, @"Minimize", @selector(performMiniaturize:), @"m");
    add(windows, @"Close", @selector(performClose:), @"w");
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = windows;
}

} // namespace

std::optional<std::filesystem::path> open_file(void *, const std::string &title, const std::string &,
                                              const std::vector<std::string> &patterns) {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = text(title);
    NSMutableArray<UTType *> *types = [NSMutableArray array];
    for (const auto &pattern : patterns) {
        if (!pattern.starts_with("*.")) continue;
        if (UTType *type = [UTType typeWithFilenameExtension:text(pattern.substr(2))]) {
            if (![types containsObject:type]) [types addObject:type];
        }
    }
    if (types.count != 0) panel.allowedContentTypes = types;
    return selected_path(panel);
}

std::optional<std::filesystem::path> open_folder(void *, const std::string &title) {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = text(title);
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    return selected_path(panel);
}

std::optional<std::filesystem::path> save_file(void *, const std::string &title, const std::string &default_name) {
    NSSavePanel *panel = [NSSavePanel savePanel];
    panel.title = text(title);
    panel.nameFieldStringValue = text(default_name);
    return selected_path(panel);
}

bool copy_to_clipboard(void *, const std::string &utf8) {
    NSString *value = text(utf8);
    if (value == nil) return false;
    NSPasteboard *clipboard = [NSPasteboard generalPasteboard];
    [clipboard clearContents];
    return [clipboard setString:value forType:NSPasteboardTypeString];
}

void style_window(void *window) {
    make_menu_bar((__bridge NSWindow *)window);
    NSData *icon = [NSData dataWithBytes:kAppIconPng length:kAppIconPngSize];
    [NSApp setApplicationIconImage:[[NSImage alloc] initWithData:icon]];
}

void show_window(void *window, bool shown) {
    NSWindow *native = (__bridge NSWindow *)window;
    if (shown) [native makeKeyAndOrderFront:nil];
    else [native orderOut:nil];
}

void show_error(const std::string &title, const std::string &message) {
    std::fprintf(stderr, "%s: %s\n", title.c_str(), message.c_str());
    [NSApplication sharedApplication];
    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleCritical;
    alert.messageText = text(title);
    alert.informativeText = text(message);
    [alert runModal];
}

void before_quit(std::function<void()> work) {
    [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationWillTerminateNotification
                                                    object:nil
                                                     queue:nil
                                                usingBlock:^(NSNotification *) { work(); }];
}

} // namespace mhf::launcher::platform
