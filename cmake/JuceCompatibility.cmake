# Narrow compatibility fixes for the pinned JUCE 6 fork. No change to the audio protocol.
function(aw_patch_juce relative before after)
    set(path "${JUCE_SOURCE_DIR}/${relative}")
    file(READ "${path}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    string(FIND "${source}" "${after}" already_patched)
    if(NOT already_patched EQUAL -1)
        return()
    endif()
    string(FIND "${source}" "${before}" original)
    if(original EQUAL -1)
        message(FATAL_ERROR "Pinned JUCE compatibility context changed: ${relative}")
    endif()
    string(REPLACE "${before}" "${after}" source "${source}")
    file(WRITE "${path}" "${source}")
endfunction()

if(WIN32)
    aw_patch_juce(modules/juce_core/system/juce_TargetPlatform.h
[=[  #define JUCE_LITTLE_ENDIAN 1

  #define JUCE_INTEL 1
#endif]=]
[=[  #define JUCE_LITTLE_ENDIAN 1

  // AudioWire: the pinned fork predates native Windows ARM64 detection.
  #if defined (_M_ARM64) || defined (_M_ARM) || defined (__aarch64__)
    #define JUCE_ARM 1
  #else
    #define JUCE_INTEL 1
  #endif
#endif]=])
    aw_patch_juce(modules/juce_core/native/juce_win32_SystemStats.cpp
        "#if JUCE_MSVC && ! defined (__INTEL_COMPILER)"
        "#if JUCE_INTEL && JUCE_MSVC && ! defined (__INTEL_COMPILER)")
    aw_patch_juce(modules/juce_core/native/juce_win32_SystemStats.cpp
        "#if JUCE_MINGW || JUCE_CLANG\nstatic void callCPUID"
[=[#if JUCE_ARM
static void callCPUID (int result[4], int)
{
    // There is no x86 CPUID on ARM; keep all x86 capability bits clear.
    for (int i = 0; i < 4; ++i) result[i] = 0;
}
#elif JUCE_MINGW || JUCE_CLANG
static void callCPUID]=])
    aw_patch_juce(modules/juce_core/native/juce_win32_SystemStats.cpp
        "   #if JUCE_MSVC\n    // MS intrinsics version..."
        "   #if JUCE_ARM\n    return 0; // CPU cycle probing is unavailable in this pinned ARM port.\n   #elif JUCE_MSVC\n    // MS intrinsics version...")
    aw_patch_juce(modules/juce_core/native/juce_win32_SystemStats.cpp
        "int SystemStats::getCpuSpeedInMegahertz()\n{\n    auto cycles"
        "int SystemStats::getCpuSpeedInMegahertz()\n{\n   #if JUCE_ARM\n    return 0; // Report unknown instead of a fabricated x86 clock result.\n   #else\n    auto cycles")
    aw_patch_juce(modules/juce_core/native/juce_win32_SystemStats.cpp
        "    }\n}\n\n\n//==============================================================================\nbool Time::setSystemTimeToThisTime() const"
        "    }\n   #endif\n}\n\n\n//==============================================================================\nbool Time::setSystemTimeToThisTime() const")
endif()

if(CMAKE_HOST_APPLE)
    # juceaide is a headless host build tool; AudioWire ships no macOS GUI app.
    # Its unused window-snapshot helper calls an API removed from the macOS 15 SDK.
    aw_patch_juce(modules/juce_gui_basics/native/juce_mac_Windowing.mm
        "static Image createNSWindowSnapshot (NSWindow* nsWindow)\n{\n    JUCE_AUTORELEASEPOOL"
        "static Image createNSWindowSnapshot (NSWindow* nsWindow)\n{\n   #if MAC_OS_X_VERSION_MAX_ALLOWED >= 150000\n    ignoreUnused (nsWindow);\n    return {}; // AudioWire: unused by the headless juceaide tool.\n   #else\n    JUCE_AUTORELEASEPOOL")
    aw_patch_juce(modules/juce_gui_basics/native/juce_mac_Windowing.mm
        "        return result;\n    }\n}\n\nImage createSnapshotOfNativeWindow (void* nativeWindowHandle)"
        "        return result;\n    }\n   #endif\n}\n\nImage createSnapshotOfNativeWindow (void* nativeWindowHandle)")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    # iOS 27+ (Xcode 27 SDK) requires the UIScene lifecycle and terminates apps
    # that only implement legacy UIApplicationDelegate window management.
    aw_patch_juce(modules/juce_gui_basics/native/juce_ios_UIViewComponentPeer.mm
        "static UIInterfaceOrientation getWindowOrientation()"
[=[#if defined (__IPHONE_13_0)
static UIWindowScene* juceActiveWindowScene = nil;

static UIWindowScene* getActiveWindowScene()
{
    if (@available (iOS 13.0, *))
    {
        if (juceActiveWindowScene != nil)
            return juceActiveWindowScene;

        for (UIScene* scene in [UIApplication sharedApplication].connectedScenes)
            if ([scene isKindOfClass: [UIWindowScene class]]
                && scene.activationState == UISceneActivationStateForegroundActive)
                return (UIWindowScene*) scene;

        for (UIScene* scene in [UIApplication sharedApplication].connectedScenes)
            if ([scene isKindOfClass: [UIWindowScene class]])
                return (UIWindowScene*) scene;
    }

    return nil;
}
#endif

static UIInterfaceOrientation getWindowOrientation()]=])

    aw_patch_juce(modules/juce_gui_basics/native/juce_ios_UIViewComponentPeer.mm
        "        window = [[JuceUIWindow alloc] initWithFrame: r];"
[=[       #if defined (__IPHONE_13_0)
        if (@available (iOS 13.0, *))
        {
            if (auto* scene = getActiveWindowScene())
            {
                window = [[JuceUIWindow alloc] initWithWindowScene: scene];
                window.frame = r;
            }
            else
            {
                window = [[JuceUIWindow alloc] initWithFrame: r];
            }
        }
        else
       #endif
        {
            window = [[JuceUIWindow alloc] initWithFrame: r];
        }]=])

    aw_patch_juce(modules/juce_gui_basics/native/juce_ios_UIViewComponentPeer.mm
[=[void UIViewComponentPeer::setVisible (bool shouldBeVisible)
{
    if (! isSharedWindow)
        window.hidden = ! shouldBeVisible;]=]
[=[void UIViewComponentPeer::setVisible (bool shouldBeVisible)
{
    if (! isSharedWindow)
    {
       #if defined (__IPHONE_13_0)
        if (@available (iOS 13.0, *))
            if (shouldBeVisible && window.windowScene == nil)
                if (auto* scene = getActiveWindowScene())
                    window.windowScene = scene;
       #endif

        window.hidden = ! shouldBeVisible;
    }]=])

    aw_patch_juce(modules/juce_gui_basics/native/juce_ios_Windowing.mm
[=[- (void) applicationDidFinishLaunching: (UIApplication*) application
{
    ignoreUnused (application);
    initialiseJuce_GUI();

    if (auto* app = JUCEApplicationBase::createInstance())
    {
        if (! app->initialiseApp())
            exit (app->shutdownApp());
    }
    else
    {
        jassertfalse; // you must supply an application object for an iOS app!
    }
}]=]
[=[- (void) applicationDidFinishLaunching: (UIApplication*) application
{
    ignoreUnused (application);

    if (JUCEApplicationBase::getInstance() != nullptr)
        return;

    initialiseJuce_GUI();

    if (auto* app = JUCEApplicationBase::createInstance())
    {
        if (! app->initialiseApp())
            exit (app->shutdownApp());
    }
    else
    {
        jassertfalse; // you must supply an application object for an iOS app!
    }
}

- (BOOL) application: (UIApplication*) application didFinishLaunchingWithOptions: (NSDictionary*) launchOptions
{
    ignoreUnused (launchOptions);

    if ([[NSBundle mainBundle] objectForInfoDictionaryKey: @"UIApplicationSceneManifest"] == nil)
        [self applicationDidFinishLaunching: application];

    return YES;
}

#if defined (__IPHONE_13_0)
- (UISceneConfiguration*) application: (UIApplication*) application
  configurationForConnectingSceneSession: (UISceneSession*) connectingSceneSession
                                 options: (UISceneConnectionOptions*) options API_AVAILABLE(ios(13.0))
{
    ignoreUnused (application, options);
    auto* config = [[[UISceneConfiguration alloc] initWithName: @"Default Configuration"
                                                  sessionRole: connectingSceneSession.role] autorelease];
    config.delegateClass = NSClassFromString (@"JuceSceneDelegate");
    return config;
}
#endif]=])

    aw_patch_juce(modules/juce_gui_basics/native/juce_ios_Windowing.mm
[=[@end

namespace juce
{

int juce_iOSMain]=]
[=[@end

#if defined (__IPHONE_13_0)
API_AVAILABLE(ios(13.0))
@interface JuceSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property (strong, nonatomic) UIWindow* window;
@end

@implementation JuceSceneDelegate

- (void) dealloc
{
    [_window release];
    [super dealloc];
}

static void juce_handleSceneURL (NSURL* url)
{
    if (url == nil)
        return;

    if ([[url absoluteString] hasPrefix: @"audiowire://"])
    {
        if (auto* app = juce::JUCEApplicationBase::getInstance())
            app->anotherInstanceStarted (juce::nsStringToJuce ([url absoluteString]));
        return;
    }

    auto* delegate = [UIApplication sharedApplication].delegate;
    if (delegate != nil && [delegate isKindOfClass: [JuceAppStartupDelegate class]])
        [(JuceAppStartupDelegate*) delegate application: [UIApplication sharedApplication]
                                                openURL: url
                                      sourceApplication: nil
                                             annotation: @{}];
}

- (void) scene: (UIScene*) scene willConnectToSession: (UISceneSession*) session options: (UISceneConnectionOptions*) connectionOptions
{
    ignoreUnused (session);

    UIWindowScene* windowScene = [scene isKindOfClass: [UIWindowScene class]] ? (UIWindowScene*) scene : nil;
    if (windowScene != nil)
        juce::juceActiveWindowScene = windowScene;

    if (juce::JUCEApplicationBase::getInstance() == nullptr)
    {
        auto* delegate = [UIApplication sharedApplication].delegate;
        if (delegate != nil && [delegate isKindOfClass: [JuceAppStartupDelegate class]])
            [(JuceAppStartupDelegate*) delegate applicationDidFinishLaunching: [UIApplication sharedApplication]];
    }

    if (windowScene != nil)
    {
        for (int i = 0; i < juce::ComponentPeer::getNumPeers(); ++i)
        {
            if (auto* peer = dynamic_cast<juce::UIViewComponentPeer*> (juce::ComponentPeer::getPeer (i)))
            {
                if (! peer->isSharedWindow && peer->window != nil)
                {
                    if (peer->window.windowScene == nil)
                        peer->window.windowScene = windowScene;

                    if (self.window == nil)
                        self.window = peer->window;
                }
            }
        }

        if (self.window != nil)
            [self.window makeKeyAndVisible];
    }

    for (UIOpenURLContext* ctx in connectionOptions.URLContexts)
        juce_handleSceneURL (ctx.URL);
}

- (void) scene: (UIScene*) scene openURLContexts: (NSSet<UIOpenURLContext*>*) URLContexts
{
    if ([scene isKindOfClass: [UIWindowScene class]])
        juce::juceActiveWindowScene = (UIWindowScene*) scene;

    if (juce::JUCEApplicationBase::getInstance() == nullptr)
    {
        auto* delegate = [UIApplication sharedApplication].delegate;
        if (delegate != nil && [delegate isKindOfClass: [JuceAppStartupDelegate class]])
            [(JuceAppStartupDelegate*) delegate applicationDidFinishLaunching: [UIApplication sharedApplication]];
    }

    for (UIOpenURLContext* ctx in URLContexts)
        juce_handleSceneURL (ctx.URL);
}

- (void) sceneDidBecomeActive: (UIScene*) scene
{
    if ([scene isKindOfClass: [UIWindowScene class]])
        juce::juceActiveWindowScene = (UIWindowScene*) scene;

    juce::isIOSAppActive = true;
}

- (void) sceneWillResignActive: (UIScene*) scene
{
    ignoreUnused (scene);
    juce::isIOSAppActive = false;

    for (int i = juce::appBecomingInactiveCallbacks.size(); --i >= 0;)
        juce::appBecomingInactiveCallbacks.getReference(i)->appBecomingInactive();
}

- (void) sceneDidEnterBackground: (UIScene*) scene
{
    ignoreUnused (scene);

    if (auto* app = juce::JUCEApplicationBase::getInstance())
        app->suspended();
}

- (void) sceneWillEnterForeground: (UIScene*) scene
{
    ignoreUnused (scene);

    if (auto* app = juce::JUCEApplicationBase::getInstance())
        app->resumed();
}

- (void) sceneDidDisconnect: (UIScene*) scene
{
    if (juce::juceActiveWindowScene == scene)
        juce::juceActiveWindowScene = nil;
}

@end
#endif

namespace juce
{

int juce_iOSMain]=])

    aw_patch_juce(modules/juce_gui_basics/native/juce_ios_Windowing.mm
[=[struct TemporaryWindow
{
    UIWindow* window = [[UIWindow alloc] init];
    ~TemporaryWindow() noexcept { [window release]; }
};]=]
[=[struct TemporaryWindow
{
    UIWindow* window = []() -> UIWindow*
    {
       #if defined (__IPHONE_13_0)
        if (@available (iOS 13.0, *))
            if (auto* scene = getActiveWindowScene())
                return [[UIWindow alloc] initWithWindowScene: scene];
       #endif
        return [[UIWindow alloc] init];
    }();
    ~TemporaryWindow() noexcept
    {
       #if defined (__IPHONE_13_0)
        if (@available (iOS 13.0, *))
            window.windowScene = nil;
       #endif
        [window release];
    }
};]=])

    aw_patch_juce(modules/juce_gui_basics/native/juce_ios_Windowing.mm
[=[void Displays::findDisplays (float masterScale)
{
    JUCE_AUTORELEASEPOOL
    {
        UIScreen* s = [UIScreen mainScreen];]=]
[=[void Displays::findDisplays (float masterScale)
{
    JUCE_AUTORELEASEPOOL
    {
        UIScreen* s = [UIScreen mainScreen];
       #if defined (__IPHONE_13_0)
        if (@available (iOS 13.0, *))
            if (auto* scene = getActiveWindowScene())
                if (scene.screen != nil)
                    s = scene.screen;
       #endif]=])
endif()
