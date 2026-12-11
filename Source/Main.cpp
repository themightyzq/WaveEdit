/*
  ==============================================================================

    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

  ==============================================================================
*/


#include "MainComponent.h"


//==============================================================================
// Crash handler — installed via juce::SystemStats::setApplicationCrashHandler.
// On a fatal signal/SEH exception JUCE invokes this with a platform-specific
// payload. We append a single record to ~/Library/Logs/WaveEdit/crashes/ so
// the user has something concrete to attach when filing an issue.
//
// Caveat: a crash handler runs in a constrained signal context. JUCE's own
// example uses high-level juce::String/File code, which technically may
// allocate; in practice the OS still produces its own crash report if our
// handler itself fails, so this is best-effort logging on top of the system
// crash dialog.
static void waveeditCrashHandler(void* /*platformData*/) noexcept
{
    auto crashesDir = juce::FileLogger::getSystemLogFileFolder()
                         .getChildFile("WaveEdit")
                         .getChildFile("crashes");
    crashesDir.createDirectory();

    auto stamp = juce::Time::getCurrentTime().formatted("%Y-%m-%d_%H-%M-%S");
    auto crashFile = crashesDir.getChildFile("crash-" + stamp + ".txt");

    juce::String body;
    body << "WaveEdit crash report\n";
    body << "=====================\n";
    body << "Time:        " << juce::Time::getCurrentTime().toString(true, true, true) << "\n";
    body << "Version:     " << WAVEEDIT_VERSION_STRING << "\n";
    body << "OS:          " << juce::SystemStats::getOperatingSystemName() << "\n";
    body << "CPU:         " << juce::SystemStats::getCpuVendor() << " ("
         << juce::SystemStats::getNumCpus() << " cores)\n";
    body << "\nStack backtrace:\n";
    body << juce::SystemStats::getStackBacktrace();
    body << "\n";

    crashFile.replaceWithText(body);
}

//==============================================================================
/**
 * Main application class.
 * Handles application lifecycle and main window creation.
 */
class WaveEditApplication : public juce::JUCEApplication
{
public:
    WaveEditApplication() {}

    const juce::String getApplicationName() override
    {
        return "WaveEdit";
    }

    const juce::String getApplicationVersion() override
    {
        return WAVEEDIT_VERSION_STRING;
    }

    /** Commands reach the main window from anywhere in the app.

        JUCE resolves a command (for a menu item's enabled state, and when it
        is chosen) from the window with keyboard focus. A dialog or tool window
        (Looping Tools, EQ, plugin chain...) holds no command target, so JUCE
        falls back to this application object -- which, by default, ends the
        chain. Every WaveEdit command then looked unavailable and the menu bar
        greyed it out whenever such a window was in front (and kept it greyed,
        see MainComponent::refreshMenuStateIfChanged). Chaining on to the main
        window's MainComponent makes menus work whatever window is in front,
        as on any Mac app. */
    juce::ApplicationCommandTarget* getNextCommandTarget() override
    {
        if (mainWindow != nullptr)
            return dynamic_cast<juce::ApplicationCommandTarget*>(mainWindow->getContentComponent());
        return nullptr;
    }

    bool moreThanOneInstanceAllowed() override
    {
        // Single instance: WaveEdit is tab-based, so files opened from Finder
        // ("Open With" / double-click) route to the running instance as new
        // tabs via anotherInstanceStarted() rather than spawning new windows.
        return false;
    }

    /** Extract an openable file path from a launch command line, if any.
        Used for Finder "Open With" / double-click and `WaveEdit file.wav`. */
    static juce::File fileFromCommandLine(const juce::String& commandLine)
    {
        auto trimmed = commandLine.trim().unquoted().trim();
        if (trimmed.isEmpty() || trimmed.startsWith("-"))
            return {};

        juce::File f = juce::File::isAbsolutePath(trimmed)
                           ? juce::File(trimmed)
                           : juce::File::getCurrentWorkingDirectory().getChildFile(trimmed);
        return f.existsAsFile() ? f : juce::File();
    }

    /** Load @p file into the running MainComponent if it's a real file. */
    void openFileInMainWindow(const juce::File& file)
    {
        if (file == juce::File() || mainWindow == nullptr)
            return;

        if (auto* mainComp = dynamic_cast<MainComponent*>(mainWindow->getContentComponent()))
            mainComp->loadFile(file);

        mainWindow->toFront(true);
    }

    void initialise(const juce::String& commandLine) override
    {
        // Install a file logger so juce::Logger::writeToLog() ends up in a
        // documented, user-discoverable place. JUCE picks the platform-correct
        // location: ~/Library/Logs/WaveEdit/WaveEdit.log on macOS,
        // %APPDATA%\WaveEdit\WaveEdit.log on Windows,
        // ~/.config/WaveEdit/WaveEdit.log on Linux.
        m_fileLogger.reset(juce::FileLogger::createDefaultAppLogger(
            "WaveEdit",
            "WaveEdit.log",
            "WaveEdit " + getApplicationVersion() + " session log"));
        juce::Logger::setCurrentLogger(m_fileLogger.get());
        juce::Logger::writeToLog("WaveEdit " + getApplicationVersion() + " starting up");

        // Install crash handler so we capture a backtrace alongside the
        // session log when the OS terminates the process.
        juce::SystemStats::setApplicationCrashHandler(&waveeditCrashHandler);

        // Set custom LookAndFeel with WCAG-compliant focus indicators
        m_lookAndFeel = std::make_unique<waveedit::WaveEditLookAndFeel>();
        juce::LookAndFeel::setDefaultLookAndFeel(m_lookAndFeel.get());

        // Initialize audio device manager
        juce::String audioError = m_audioDeviceManager.initialise(
            2,      // number of input channels
            2,      // number of output channels
            nullptr, // saved state
            true);   // select default device

        if (audioError.isNotEmpty())
        {
            juce::Logger::writeToLog("Audio initialization error: " + audioError);
        }

        // Create main window
        mainWindow.reset(new MainWindow(getApplicationName(), m_audioDeviceManager));

        // Open a file passed on the command line (direct CLI launch, and on
        // Windows/Linux the Finder/Explorer "open document" path). On macOS the
        // open-document event arrives via anotherInstanceStarted() instead.
        openFileInMainWindow(fileFromCommandLine(commandLine));

        // Crash-recovery for UNTITLED takes (e.g. a recording never saved, then
        // a crash): titled documents are offered recovery when reopened, but an
        // untitled take has no path to reopen, so it must be scanned for at
        // launch (UX finding 2). Deferred one tick so the main window is on
        // screen before the modal appears, matching the app's other startup
        // dialogs.
        if (mainWindow != nullptr)
        {
            juce::Component::SafePointer<MainComponent> safeComp(
                dynamic_cast<MainComponent*>(mainWindow->getContentComponent()));
            juce::Timer::callAfterDelay(600, [safeComp]() mutable
            {
                if (safeComp != nullptr)
                    safeComp->offerUntitledCrashRecovery();
            });
        }
    }

    void shutdown() override
    {
        // Clean up on exit
        mainWindow = nullptr;

        // Detach the file logger before destroying it.
        juce::Logger::writeToLog("WaveEdit shutting down cleanly");
        juce::Logger::setCurrentLogger(nullptr);
        m_fileLogger.reset();
    }

    void systemRequestedQuit() override
    {
        // Check for unsaved changes in any document
        if (auto* mainComp = dynamic_cast<MainComponent*>(mainWindow->getContentComponent()))
        {
            if (mainComp->hasUnsavedChanges())
            {
                // Show warning and get user choice
                juce::NativeMessageBox::showYesNoCancelBox(
                    juce::MessageBoxIconType::WarningIcon,
                    "Unsaved Changes",
                    "You have unsaved changes. Do you want to save before quitting?",
                    nullptr,
                    juce::ModalCallbackFunction::create([mainComp](int choice)
                    {
                        if (choice == 1)  // Yes - Save and quit
                        {
                            // saveAllModifiedDocuments() now handles UNTITLED
                            // documents too: it prompts Save As / Discard /
                            // Cancel per untitled take (e.g. a fresh recording)
                            // instead of silently discarding it (UX finding 2).
                            // It returns false if the user cancelled any prompt
                            // or a save failed, in which case we must NOT quit.
                            if (mainComp->saveAllModifiedDocuments())
                            {
                                quit();
                            }
                        }
                        else if (choice == 2)  // No - Quit without saving
                        {
                            quit();
                        }
                        // Cancel (0) - Do nothing
                    })
                );
                return;  // Don't quit immediately - let callback handle it
            }
        }

        // No unsaved changes, quit immediately
        quit();
    }

    void anotherInstanceStarted(const juce::String& commandLine) override
    {
        // A second launch (or a macOS Finder "Open With" / double-click) was
        // routed here because we're single-instance. Open the file as a new tab
        // in the existing window.
        openFileInMainWindow(fileFromCommandLine(commandLine));
    }

    /**
     * Main application window.
     */
    class MainWindow : public juce::DocumentWindow
    {
    public:
        MainWindow(juce::String name, juce::AudioDeviceManager& deviceManager)
            : DocumentWindow(name,
                             juce::Desktop::getInstance().getDefaultLookAndFeel()
                                 .findColour(juce::ResizableWindow::backgroundColourId),
                             DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar(true);

            // Create main component with audio device manager
            auto* mainComp = new MainComponent(deviceManager);
            setContentOwned(mainComp, true);

            // Set up menu bar
           #if JUCE_MAC
            // On macOS the menus live in the native system menu bar at the top
            // of the screen (registered via MenuBarModel::setMacMainMenu in
            // MainComponent). Do NOT also add an in-window bar — that would
            // duplicate every menu and waste a row inside the window.
           #else
            setMenuBar(mainComp, 30);
           #endif

           #if JUCE_IOS || JUCE_ANDROID
            setFullScreen(true);
           #else
            setResizable(true, true);
            centreWithSize(getWidth(), getHeight());
           #endif

            setVisible(true);

            // Create tooltip window for toolbar buttons and other UI elements
            m_tooltipWindow = std::make_unique<juce::TooltipWindow>(this, 500);
        }

        ~MainWindow() override
        {
            // Clear menu bar before deleting content
            setMenuBar(nullptr);
        }

        void closeButtonPressed() override
        {
            // Handle close button - in future, check for unsaved changes
            JUCEApplication::getInstance()->systemRequestedQuit();
        }

    private:
        std::unique_ptr<juce::TooltipWindow> m_tooltipWindow;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
    };

private:
    std::unique_ptr<waveedit::WaveEditLookAndFeel> m_lookAndFeel;
    juce::AudioDeviceManager m_audioDeviceManager;
    std::unique_ptr<MainWindow> mainWindow;
    std::unique_ptr<juce::FileLogger> m_fileLogger;
};

//==============================================================================
// Custom main() to support out-of-process plugin scanning.
// When launched with --waveedit-plugin-scanner, we run as a scanner subprocess
// instead of the main GUI application. This is critical for crash isolation.
//
// IMPORTANT: The scanner worker runs BEFORE JUCE is initialized, so we must
// pass the command line directly - it cannot use JUCEApplication methods.
//
// When defining custom main(), we must also set up the createInstance pointer
// that JUCE uses to create the application instance. The START_JUCE_APPLICATION
// macro normally does this, but since we're providing our own main(), we need
// to do it manually.

// Forward declaration of the application factory function
static juce::JUCEApplicationBase* juce_CreateApplication() { return new WaveEditApplication(); }

// CLI flag handling shared across platforms. Returns true if a flag was
// handled and main() should exit without launching the GUI.
static bool handleCommandLineFlags(const juce::String& commandLine, int& exitCode)
{
    auto trimmed = commandLine.trim();
    if (trimmed.startsWithIgnoreCase("--help") || trimmed.startsWithIgnoreCase("-h")
        || trimmed == "/?" || trimmed == "help")
    {
        std::printf(
            "WaveEdit - Professional Audio Editor\n"
            "\n"
            "Usage: WaveEdit [options] [file.wav]\n"
            "\n"
            "Options:\n"
            "  -h, --help       Show this help message and exit\n"
            "  -v, --version    Print the version and exit\n"
            "\n"
            "Without arguments, WaveEdit launches its GUI. Pass a path to a\n"
            "WAV/FLAC/OGG/MP3 file to open it on launch.\n"
            "\n"
            "See https://github.com/themightyzq/WaveEdit for more.\n");
        exitCode = 0;
        return true;
    }
    if (trimmed.startsWithIgnoreCase("--version") || trimmed.startsWithIgnoreCase("-v"))
    {
        std::printf("WaveEdit %s\n", WAVEEDIT_VERSION_STRING);
        exitCode = 0;
        return true;
    }
    return false;
}

#if JUCE_MAC
extern "C" int main(int argc, char* argv[])
{
    // Build command line string for potential worker use
    juce::String commandLine;
    for (int i = 1; i < argc; ++i)
    {
        if (i > 1)
            commandLine += " ";
        commandLine += juce::String(argv[i]);
    }

    // Check if we're being launched as a plugin scanner worker
    if (commandLine.contains(PluginScannerProtocol::kWorkerProcessArg))
    {
        // Run as scanner worker - no GUI, just IPC
        // Pass command line since JUCE isn't initialized yet
        return runPluginScannerWorker(commandLine);
    }

    // Handle --help / --version before any GUI initialization.
    int cliExit = 0;
    if (handleCommandLineFlags(commandLine, cliExit))
        return cliExit;

    // Set up the application factory - required when using custom main()
    juce::JUCEApplicationBase::createInstance = &juce_CreateApplication;

    // Normal application launch
    return juce::JUCEApplicationBase::main(argc, const_cast<const char**>(argv));
}

#elif JUCE_WINDOWS
// Use JUCE's recommended WinMain signature with proper Windows types
// Note: JUCE_BEGIN_IGNORE_WARNINGS_MSVC/END suppress warning 28251 about WinMain annotation
JUCE_BEGIN_IGNORE_WARNINGS_MSVC (28251)
extern "C" int __stdcall WinMain(struct HINSTANCE__*, struct HINSTANCE__*, char* cmdLine, int)
JUCE_END_IGNORE_WARNINGS_MSVC
{
    juce::String commandLine(cmdLine);

    // Check if we're being launched as a plugin scanner worker
    if (commandLine.contains(PluginScannerProtocol::kWorkerProcessArg))
    {
        // Run as scanner worker - no GUI, just IPC
        // Pass command line since JUCE isn't initialized yet
        return runPluginScannerWorker(commandLine);
    }

    // Handle --help / --version before any GUI initialization.
    int cliExit = 0;
    if (handleCommandLineFlags(commandLine, cliExit))
        return cliExit;

    // Set up the application factory - required when using custom main()
    juce::JUCEApplicationBase::createInstance = &juce_CreateApplication;

    // Normal application launch - on Windows, JUCEApplicationBase::main() takes no args
    // (JUCE internally handles command line via GetCommandLine() on Windows)
    return juce::JUCEApplicationBase::main();
}

#elif JUCE_LINUX
extern "C" int main(int argc, char* argv[])
{
    // Build command line string for potential worker use
    juce::String commandLine;
    for (int i = 1; i < argc; ++i)
    {
        if (i > 1)
            commandLine += " ";
        commandLine += juce::String(argv[i]);
    }

    // Check if we're being launched as a plugin scanner worker
    if (commandLine.contains(PluginScannerProtocol::kWorkerProcessArg))
    {
        // Run as scanner worker - no GUI, just IPC
        // Pass command line since JUCE isn't initialized yet
        return runPluginScannerWorker(commandLine);
    }

    // Handle --help / --version before any GUI initialization.
    int cliExit = 0;
    if (handleCommandLineFlags(commandLine, cliExit))
        return cliExit;

    // Set up the application factory - required when using custom main()
    juce::JUCEApplicationBase::createInstance = &juce_CreateApplication;

    // Normal application launch
    return juce::JUCEApplicationBase::main(argc, const_cast<const char**>(argv));
}
#endif
