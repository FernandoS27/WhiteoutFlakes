#include "app/mac_app.h"

#include "localization.h"
#include "ui/hotkeys.h"

#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

#include <array>

using whiteout::flakes::hotkeys::Hotkey;

// The target of the menu items below: an item's tag is its Hotkey.
@interface WDXMenuTarget : NSObject
- (void)run:(NSMenuItem*)item;
@end

@implementation WDXMenuTarget
- (void)run:(NSMenuItem*)item {
    whiteout::flakes::hotkeys::Trigger(static_cast<Hotkey>(item.tag));
}
@end

namespace whiteout::flakes::mac {

namespace {

std::vector<std::string>& Opened() {
    static std::vector<std::string> paths;
    return paths;
}

bool s_preciseScroll = false;
bool s_momentumScroll = false;
f64 s_magnify = 0.0;

// application:openURLs:, added to GLFW's delegate, which has none.
void OpenUrls(id, SEL, NSApplication*, NSArray<NSURL*>* urls) {
    // AppKit also hands over a file named on the command line, which main()
    // has opened already.
    NSArray<NSString*>* arguments = NSProcessInfo.processInfo.arguments;
    for (NSURL* url in urls) {
        if (!url.isFileURL || url.path == nil)
            continue;
        bool named = false;
        for (NSUInteger i = 1; i < arguments.count && !named; ++i)
            named = [[NSURL fileURLWithPath:arguments[i]].path isEqualToString:url.path];
        if (!named)
            Opened().emplace_back(url.path.UTF8String);
    }
}

struct MenuRow {
    Hotkey hotkey;
    const char* text; ///< A catalog key, or null for a separator.
};

constexpr MenuRow kFileRows[] = {
    {Hotkey::New, "menu.file.new"},        {Hotkey::Open, "menu.file.open"}, {Hotkey::Count, nullptr},
    {Hotkey::Save, "menu.file.save"},      {Hotkey::SaveAs, "menu.file.save_as"}, {Hotkey::Count, nullptr},
    {Hotkey::CloseTab, "hotkey.close_tab"},
};
constexpr MenuRow kSettingsRow{Hotkey::Settings, "menu.settings"};

// What a menu can show beside an item and run by itself: a key under Command
// or Control. A bare letter stays ImGui's, or the menu would take it from
// every text field.
void SetKey(NSMenuItem* item, Hotkey hotkey) {
    const std::span<const hotkeys::Binding> bindings = hotkeys::Bindings(hotkey);
    if (bindings.empty() || bindings[0].character != 0)
        return;
    const ImGuiKeyChord chord = bindings[0].chord;
    if ((chord & (ImGuiMod_Ctrl | ImGuiMod_Super)) == 0)
        return;
    const ImGuiKey key = static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_);
    unichar c = 0;
    if (key >= ImGuiKey_A && key <= ImGuiKey_Z)
        c = static_cast<unichar>('a' + (key - ImGuiKey_A));
    else if (key >= ImGuiKey_0 && key <= ImGuiKey_9)
        c = static_cast<unichar>('0' + (key - ImGuiKey_0));
    else if (key == ImGuiKey_Comma)
        c = ',';
    else if (key == ImGuiKey_Period)
        c = '.';
    else if (key == ImGuiKey_Backspace)
        c = NSBackspaceCharacter;
    else
        return;
    // Dear ImGui's Ctrl is the Command key here, and its Super the Control key.
    NSEventModifierFlags mods = 0;
    if (chord & ImGuiMod_Ctrl)
        mods |= NSEventModifierFlagCommand;
    if (chord & ImGuiMod_Super)
        mods |= NSEventModifierFlagControl;
    if (chord & ImGuiMod_Shift)
        mods |= NSEventModifierFlagShift;
    item.keyEquivalent = [NSString stringWithCharacters:&c length:1];
    item.keyEquivalentModifierMask = mods;
}

NSMenuItem* MakeItem(const MenuRow& row, WDXMenuTarget* target, bool keys) {
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:@(i18n::Unshape(i18n::tr(row.text)).c_str())
                                                  action:@selector(run:)
                                           keyEquivalent:@""];
    item.target = target;
    item.tag = static_cast<NSInteger>(row.hotkey);
    if (keys)
        SetKey(item, row.hotkey);
    return [item autorelease];
}

} // namespace

void InstallOpenHandler() {
    if (Class delegate = objc_getClass("GLFWApplicationDelegate"))
        class_addMethod(delegate, @selector(application:openURLs:), reinterpret_cast<IMP>(&OpenUrls), "v@:@@");
}

std::vector<std::string> TakeOpenedPaths() {
    std::vector<std::string> out;
    out.swap(Opened());
    return out;
}

void InstallGestureMonitor() {
    static id monitor = nil;
    if (monitor != nil)
        return;
    // Before GLFW's view is sent the event, so its scroll callback reads the
    // answer for the very event it is given.
    monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskMagnify | NSEventMaskScrollWheel
                                                    handler:^NSEvent*(NSEvent* event) {
                                                      if (event.type == NSEventTypeMagnify)
                                                          s_magnify += event.magnification;
                                                      else {
                                                          s_preciseScroll = event.hasPreciseScrollingDeltas;
                                                          s_momentumScroll = event.momentumPhase != NSEventPhaseNone;
                                                      }
                                                      return event;
                                                    }];
}

bool ScrollIsPrecise() {
    return s_preciseScroll;
}

bool ScrollIsMomentum() {
    return s_momentumScroll;
}

f64 TakeMagnify() {
    const f64 out = s_magnify;
    s_magnify = 0.0;
    return out;
}

void SyncMenu() {
    NSMenu* bar = NSApp.mainMenu;
    if (bar == nil || bar.numberOfItems == 0)
        return; // GLFW was asked for no menu bar
    // The language, and each command's first key. While the Hotkeys window is
    // listening the menu shows none, so a key it would run can be bound.
    static constexpr usize kRows = std::size(kFileRows) + 1;
    struct Shown {
        u32 language = ~0u; // the Localizer's generation
        bool keys = false;
        std::array<hotkeys::Binding, kRows> bindings{};
        bool operator==(const Shown&) const = default;
    };
    static Shown shown;
    Shown now;
    now.language = i18n::Localizer::instance().generation();
    now.keys = !hotkeys::Capturing();
    const auto first = [](Hotkey hotkey) {
        const std::span<const hotkeys::Binding> bindings = hotkeys::Bindings(hotkey);
        return bindings.empty() ? hotkeys::Binding{} : bindings[0];
    };
    for (usize i = 0; i < std::size(kFileRows); ++i)
        now.bindings[i] = first(kFileRows[i].hotkey);
    now.bindings[kRows - 1] = first(kSettingsRow.hotkey);
    if (now == shown)
        return;
    shown = now;

    // Outside GLFW's event pump, where nothing else drains what this makes.
    @autoreleasepool {
    static WDXMenuTarget* target = [[WDXMenuTarget alloc] init];
    static NSMenuItem* fileItem = nil;
    static NSMenuItem* settingsItem = nil;

    // File, between the application's menu and Window.
    if (fileItem == nil) {
        fileItem = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
        [bar insertItem:fileItem atIndex:1];
    }
    NSMenu* file = [[[NSMenu alloc] initWithTitle:@(i18n::Unshape(i18n::tr("menu.file")).c_str())] autorelease];
    for (const MenuRow& row : kFileRows)
        [file addItem:row.text ? MakeItem(row, target, now.keys) : [NSMenuItem separatorItem]];
    fileItem.submenu = file;

    // Settings, under About in the application's menu, as every Mac
    // application has it.
    NSMenu* app = [bar itemAtIndex:0].submenu;
    if (settingsItem != nil)
        [app removeItem:settingsItem];
    else
        [app insertItem:[NSMenuItem separatorItem] atIndex:1];
    settingsItem = [MakeItem(kSettingsRow, target, now.keys) retain];
    settingsItem.title = [settingsItem.title stringByAppendingString:@"…"];
    [app insertItem:settingsItem atIndex:2];
    [settingsItem release];
    }
}

void SetDocument(void* nsWindow, const std::string& path, bool edited) {
    if (!nsWindow)
        return;
    NSWindow* window = static_cast<NSWindow*>(nsWindow);
    @autoreleasepool {
        window.documentEdited = edited;
        NSURL* url = path.empty() ? nil : [NSURL fileURLWithPath:@(path.c_str())];
        if (url != window.representedURL && ![url isEqual:window.representedURL])
            window.representedURL = url;
    }
}

} // namespace whiteout::flakes::mac
