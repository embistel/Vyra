#include "app/app.h"

#include "app/actions.h"
#include "app/settings.h"
#include "app/settingswindow.h"
#include "app/singleinstance.h"
#include "platform/shellintegration.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QTimer>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
// Menus installed by an older version of this executable gain the current
// verbs. Only the process that does the work calls this: a multi-selection
// starts one process per file.
void refreshOutdatedShell()
{
    const QString exe = QCoreApplication::applicationFilePath();
    if (ShellIntegration::isOutdated(exe)) ShellIntegration::install(exe, Settings::koreanUi());
}

// An Explorer verb's process has nothing left to do after its job: settings
// are flushed, then the orderly teardown (CUDA context, page-locked buffers,
// DLL detach), which takes a few hundred milliseconds, is skipped.
int finishVerb(int result)
{
    QSettings().sync();
#ifdef Q_OS_WIN
    TerminateProcess(GetCurrentProcess(), UINT(result));
#endif
    return result;
}

// Explorer verbs. Each may receive many paths (a multi-selection is collected
// into one process by collectInvocations()). No dialog: compression uses the
// fastest settings and writes next to the inputs.
int runVerb(const QString &verb, const QStringList &paths)
{
    if (paths.isEmpty()) return 1;
    bool ok = true;
    if (verb == QStringLiteral("add-7z")) {
        ok = !Actions::compressQuick(nullptr, paths, vyra::Format::SevenZip).isEmpty();
    } else if (verb == QStringLiteral("add-zip")) {
        ok = !Actions::compressQuick(nullptr, paths, vyra::Format::Zip).isEmpty();
    } else if (verb == QStringLiteral("add-gz") || verb == QStringLiteral("add-lz4")) {
        const vyra::Format format = verb == QStringLiteral("add-gz") ? vyra::Format::Gzip : vyra::Format::Lz4;
        ok = Actions::compressEach(nullptr, paths, Settings::compressOptions(format));
    } else if (verb == QStringLiteral("extract-here") || verb == QStringLiteral("extract-folder")) {
        for (const QString &archive : paths) {
            const QString dest = verb == QStringLiteral("extract-here") ? Actions::smartDestination(archive)
                                                                       : Actions::folderDestination(archive);
            ok &= Actions::extract(nullptr, archive, dest);
        }
    } else if (verb == QStringLiteral("test")) {
        for (const QString &archive : paths) ok &= Actions::test(nullptr, archive);
    }
    return ok ? 0 : 1;
}

// Verbs of the 0.2 menus, which stay until an MSI of this version replaces
// them (a portable menu is refreshed by refreshOutdatedShell()).
QString currentVerb(const QString &verb)
{
    if (verb == QStringLiteral("compress")) return QStringLiteral("add-7z");
    if (verb == QStringLiteral("extract-dialog")) return QStringLiteral("extract-folder");
    return verb;
}
}

int App::run(QApplication &application)
{
    QCommandLineParser parser;
    parser.setApplicationDescription(QCoreApplication::translate("App", "Fast 7z / zip compression and extraction from the Explorer menu"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("paths"),
        QCoreApplication::translate("App", "Paths for a verb. Without a verb, archives are extracted here and anything else is compressed to .7z"),
        QStringLiteral("[paths...]"));
    const QStringList verbs = {QStringLiteral("add-7z"), QStringLiteral("add-zip"), QStringLiteral("extract-here"),
                               QStringLiteral("extract-folder"), QStringLiteral("test"), QStringLiteral("add-gz"),
                               QStringLiteral("add-lz4"), QStringLiteral("compress"), QStringLiteral("extract-dialog")};
    parser.addOption({QStringLiteral("add-7z"), QCoreApplication::translate("App", "Compress the paths to <name>.7z")});
    parser.addOption({QStringLiteral("add-zip"), QCoreApplication::translate("App", "Compress the paths to <name>.zip")});
    parser.addOption({QStringLiteral("extract-here"), QCoreApplication::translate("App", "Extract next to the archive")});
    parser.addOption({QStringLiteral("extract-folder"), QCoreApplication::translate("App", "Extract into a folder named after the archive")});
    parser.addOption({QStringLiteral("test"), QCoreApplication::translate("App", "Test archive integrity")});
    parser.addOption({QStringLiteral("add-gz"), QCoreApplication::translate("App", "Compress each file to <file>.gz")});
    parser.addOption({QStringLiteral("add-lz4"), QCoreApplication::translate("App", "Compress each file to <file>.lz4")});
    // Verbs of older menus, still accepted.
    for (const QString &legacy : {QStringLiteral("compress"), QStringLiteral("extract-dialog")}) {
        QCommandLineOption option(legacy);
        option.setFlags(QCommandLineOption::HiddenFromHelp);
        parser.addOption(option);
    }
    parser.addOption({QStringLiteral("install-shell"), QCoreApplication::translate("App", "Install Windows Explorer integration")});
    parser.addOption({QStringLiteral("uninstall-shell"), QCoreApplication::translate("App", "Remove Windows Explorer integration")});
    parser.process(application);

    QStringList paths;
    for (const QString &p : parser.positionalArguments()) paths << QFileInfo(p).absoluteFilePath();

    if (parser.isSet(QStringLiteral("install-shell")) || parser.isSet(QStringLiteral("uninstall-shell"))) {
        const bool installing = parser.isSet(QStringLiteral("install-shell"));
        // The installer's menu belongs to Windows Installer. Removing a
        // portable copy's per-user menu (which may hide it) stays possible.
        if (ShellIntegration::isInstallerManaged() && (installing || !ShellIntegration::hasPortableMenu())) {
            QMessageBox::information(nullptr, QStringLiteral("Vyra"),
                QCoreApplication::translate("App", "Explorer integration is managed by the Vyra installer.\nTo change or remove it, use Windows Installed apps."));
            return 1;
        }
        QString error;
        const bool ok = installing ? ShellIntegration::install(QCoreApplication::applicationFilePath(), Settings::koreanUi(), &error)
                                   : ShellIntegration::uninstall(&error);
        if (!ok) QMessageBox::critical(nullptr, QStringLiteral("Vyra"), error);
        return ok ? 0 : 1;
    }

    QString verb;
    for (const QString &v : verbs) {
        if (parser.isSet(v)) {
            verb = currentVerb(v);
            break;
        }
    }
    // Paths without a verb: files dropped on Vyra.exe, or an "Open with"
    // entry of an older version. Archives are extracted next to themselves,
    // anything else is compressed to .7z.
    if (verb.isEmpty() && !paths.isEmpty()) {
        const bool archives = std::all_of(paths.cbegin(), paths.cend(), [](const QString &p) {
            return QFileInfo(p).isFile() && Actions::isArchivePath(p);
        });
        verb = archives ? QStringLiteral("extract-here") : QStringLiteral("add-7z");
    }
    if (!verb.isEmpty()) {
        application.setQuitOnLastWindowClosed(false);
        const auto collected = collectInvocations(verb, paths);
        if (!collected) return 0; // handed over to the collecting process
        refreshOutdatedShell();
        return finishVerb(runVerb(verb, *collected));
    }

    refreshOutdatedShell();
    SettingsWindow window;
    window.show();
    // Documentation aid: VYRA_SCREENSHOT=<dir> saves this window as a PNG and
    // exits (works with -platform offscreen).
    const QString shots = qEnvironmentVariable("VYRA_SCREENSHOT");
    if (!shots.isEmpty()) {
        QTimer::singleShot(500, &window, [&window, shots] {
            window.grab().save(QDir(shots).filePath(QStringLiteral("settings-window.png")));
            QCoreApplication::quit();
        });
    }
    return application.exec();
}
