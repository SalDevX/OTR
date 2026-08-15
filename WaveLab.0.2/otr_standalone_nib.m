/* The standalone's main menu and window, built in code instead of loaded from
 * a nib.
 *
 * WHY THIS EXISTS. clap-wrapper's standalone ships MainMenu.xib, and compiling
 * a .xib into a .nib needs `ibtool`, which comes only with the full Xcode
 * application -- not with the Command Line Tools. Its CMake does
 * `find_program(IBTOOL ibtool REQUIRED)`, so on a machine with just the CLT the
 * whole configure fails and no plugin builds at all, standalone or otherwise.
 *
 * Requiring a ~10 GB Xcode install to place a Quit item in a menu bar is a poor
 * trade, and it is the same trade this project has already declined twice: no
 * Homebrew for customers, static cairo instead. So the nib is skipped and the
 * three things it actually provided are made here.
 *
 * WHAT THE NIB PROVIDED, all of which has to be replaced together:
 *
 *   1. the main menu, including Quit -- without it there is no way to leave
 *      the app short of force-quitting it;
 *   2. an instance of ClapWrapperAppDelegate, set as NSApp's delegate. This is
 *      the important one: NSApplicationMain() with no nib leaves NSApp with NO
 *      delegate, so applicationDidFinishLaunching never fires, doSetup never
 *      runs, and the app launches into an empty screen with the audio thread
 *      never started. It looks like a hang and is really a missing object.
 *   3. the NSWindow wired to that delegate's `window` outlet. AppDelegate.mm
 *      only ever says [self window] and never creates one, so a nil outlet
 *      means every window call is a silent no-op on nil.
 *
 * COUPLING, and how it fails. The class name and the `window` outlet are
 * clap-wrapper's, reached by name at runtime. If a future version renames
 * either, this stops working -- so it checks and complains loudly to the
 * system log rather than leaving a blank screen to be puzzled over. Revisit
 * when bumping clap-wrapper; the alternative is Xcode on the build machine.
 */
#import <Cocoa/Cocoa.h>

static void otr_build_menu(NSString* appName)
{
    if ([NSApp mainMenu]) return;            /* a nib got here first */

    NSMenu* bar = [[NSMenu alloc] initWithTitle:@""];

    /* The application menu is whichever item is FIRST; its own title is
       ignored and macOS substitutes the process name. */
    NSMenuItem* appItem = [[NSMenuItem alloc] initWithTitle:@"" action:NULL keyEquivalent:@""];
    [bar addItem:appItem];

    NSMenu* appMenu = [[NSMenu alloc] initWithTitle:appName];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"About %@", appName]
                       action:@selector(orderFrontStandardAboutPanel:)
                keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];

    /* clap-wrapper's own action, so the standalone keeps its device picker.
       Added only if the delegate really responds to it -- a menu item wired to
       a selector nobody implements is simply dead, and silently so. */
    [appMenu addItemWithTitle:@"Audio Settings…"
                       action:@selector(openAudioSettingsWindow:)
                keyEquivalent:@","];

    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"Hide %@", appName]
                       action:@selector(hide:) keyEquivalent:@"h"];
    NSMenuItem* hideOthers =
        [appMenu addItemWithTitle:@"Hide Others"
                           action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
    [hideOthers setKeyEquivalentModifierMask:(NSEventModifierFlagCommand |
                                              NSEventModifierFlagOption)];
    [appMenu addItemWithTitle:@"Show All"
                       action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"Quit %@", appName]
                       action:@selector(terminate:) keyEquivalent:@"q"];
    [appItem setSubmenu:appMenu];

    /* A Window menu, so the panel can be minimised and brought back like any
       other app -- NSApp fills this one in itself once it is told which it is. */
    NSMenuItem* winItem = [[NSMenuItem alloc] initWithTitle:@"Window" action:NULL keyEquivalent:@""];
    NSMenu* winMenu = [[NSMenu alloc] initWithTitle:@"Window"];
    [winMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [winMenu addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [winItem setSubmenu:winMenu];
    [bar addItem:winItem];

    [NSApp setMainMenu:bar];
    [NSApp setWindowsMenu:winMenu];
}

static void otr_build_delegate_and_window(NSString* appName)
{
    if ([NSApp delegate]) return;            /* a nib got here first */

    Class cls = NSClassFromString(@"ClapWrapperAppDelegate");
    if (!cls) {
        NSLog(@"[WaveLab] ClapWrapperAppDelegate not found -- clap-wrapper has "
              @"renamed it and otr_standalone_nib.m needs updating. The app "
              @"will start with no audio and no window.");
        return;
    }

    id del = [[cls alloc] init];

    /* Size is provisional: doSetup asks the plugin for its GUI size and calls
       setContentSize straight afterwards. Resizable on purpose -- the panel
       follows its container, so the standalone gets the same drag-to-zoom the
       plugin formats have. */
    NSWindow* win = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 900, 400)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    [win setTitle:appName];
    [win center];
    [win setReleasedWhenClosed:NO];

    if (![del respondsToSelector:@selector(setWindow:)]) {
        NSLog(@"[WaveLab] ClapWrapperAppDelegate has no `window` outlet any "
              @"more -- otr_standalone_nib.m needs updating.");
    } else {
        [del setValue:win forKey:@"window"];
    }

    [NSApp setDelegate:del];
}

/* Runs before main(), which only registers the observer -- NSApp does not
   exist yet. NSApplicationMain() then creates it and posts this notification
   before applicationDidFinishLaunching:, which is the last moment a delegate
   can be installed and still receive that message. */
__attribute__((constructor)) static void otr_standalone_nib_init(void)
{
    @autoreleasepool {
        [[NSNotificationCenter defaultCenter]
            addObserverForName:NSApplicationWillFinishLaunchingNotification
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification* note) {
                        (void)note;
                        NSString* appName =
                            [[NSProcessInfo processInfo] processName];
                        otr_build_menu(appName);
                        otr_build_delegate_and_window(appName);
                    }];
    }
}
