#include "app/app.h"

#include "app/actions.h"
#include "app/settings.h"
#include "app/settingswindow.h"
#include "app/singleinstance.h"
#include "app/text.h"
#include "app/winui.h"
#include "platform/shellintegration.h"

#include <windows.h>
#include <commctrl.h>

#include <algorithm>

namespace fs = vyra::fs;

namespace {
// Menus installed by an older version of this executable gain the current
// verbs. Only the process that does the work calls this: a multi-selection
// starts one process per file.
void refreshOutdatedShell()
{
    const std::wstring exe = WinUi::executablePath();
    if (ShellIntegration::isOutdated(exe)) ShellIntegration::install(exe, Settings::koreanUi());
}

// An Explorer verb's process has nothing left to do after its job (settings
// are in the registry already), so the orderly teardown (CUDA context,
// page-locked buffers, DLL detach), which takes a few hundred milliseconds,
// is skipped.
int finishVerb(int result)
{
    TerminateProcess(GetCurrentProcess(), UINT(result));
    return result;
}

// Explorer verbs. Each may receive many paths (a multi-selection is collected
// into one process by collectInvocations()). No dialog: compression uses the
// fastest settings and writes next to the inputs.
int runVerb(const std::wstring &verb, const std::vector<std::wstring> &list)
{
    if (list.empty()) return 1;
    const std::vector<fs::path> paths(list.begin(), list.end());
    bool ok = true;
    if (verb == L"add-7z") {
        ok = !Actions::compressQuick(paths, vyra::Format::SevenZip).empty();
    } else if (verb == L"add-zip") {
        ok = !Actions::compressQuick(paths, vyra::Format::Zip).empty();
    } else if (verb == L"add-gz" || verb == L"add-lz4") {
        const vyra::Format format = verb == L"add-gz" ? vyra::Format::Gzip : vyra::Format::Lz4;
        ok = Actions::compressEach(paths, Settings::compressOptions(format));
    } else if (verb == L"extract-here" || verb == L"extract-folder") {
        for (const fs::path &archive : paths) {
            const fs::path dest = verb == L"extract-here" ? Actions::smartDestination(archive) : Actions::folderDestination(archive);
            ok &= Actions::extract(archive, dest);
        }
    } else if (verb == L"test") {
        for (const fs::path &archive : paths) ok &= Actions::test(archive);
    }
    return ok ? 0 : 1;
}

// Verbs of the 0.2 menus, which stay until an MSI of this version replaces
// them (a portable menu is refreshed by refreshOutdatedShell()).
std::wstring currentVerb(const std::wstring &verb)
{
    if (verb == L"compress") return L"add-7z";
    if (verb == L"extract-dialog") return L"extract-folder";
    return verb;
}

const std::vector<std::wstring> kVerbs = {L"add-7z", L"add-zip", L"extract-here", L"extract-folder", L"test",
                                          L"add-gz", L"add-lz4", L"compress", L"extract-dialog"};

std::wstring usage()
{
    std::wstring text = L"Vyra.exe [--verb] [paths...]\n\n";
    text += T(L"Paths for a verb. Without a verb, archives are extracted here and anything else is compressed to .7z",
              L"명령에 전달할 경로. 명령이 없으면 압축 파일은 그 자리에 풀고, 나머지는 .7z로 압축합니다");
    text += L"\n\n";
    const std::pair<const wchar_t *, std::wstring> options[] = {
        {L"--add-7z", T(L"Compress the paths to <name>.7z", L"경로를 <이름>.7z로 압축")},
        {L"--add-zip", T(L"Compress the paths to <name>.zip", L"경로를 <이름>.zip으로 압축")},
        {L"--extract-here", T(L"Extract next to the archive", L"압축 파일 옆에 풀기")},
        {L"--extract-folder", T(L"Extract into a folder named after the archive", L"압축 파일 이름의 폴더에 풀기")},
        {L"--test", T(L"Test archive integrity", L"압축 파일 무결성 검사")},
        {L"--add-gz", T(L"Compress each file to <file>.gz", L"각 파일을 <파일>.gz로 압축")},
        {L"--add-lz4", T(L"Compress each file to <file>.lz4", L"각 파일을 <파일>.lz4로 압축")},
        {L"--install-shell", T(L"Install Windows Explorer integration", L"Windows 탐색기 통합 설치")},
        {L"--uninstall-shell", T(L"Remove Windows Explorer integration", L"Windows 탐색기 통합 제거")},
        {L"--version", L"Vyra " VYRA_VERSION_W},
    };
    for (const auto &[option, description] : options) text += std::wstring(option) + L"\n      " + description + L"\n";
    return text;
}

void showUsage(PCWSTR icon, const std::wstring &problem = {})
{
    WinUi::ask(nullptr, L"Vyra", problem.empty() ? T(L"Fast 7z / zip compression and extraction from the Explorer menu",
                                                    L"탐색기 메뉴에서 바로 하는 빠른 7z / zip 압축과 풀기")
                                                 : problem,
               usage(), icon, {{IDOK, T(L"OK", L"확인")}});
}
} // namespace

int App::run(const std::vector<std::wstring> &arguments)
{
    std::vector<std::wstring> options, paths;
    bool optionsEnded = false;
    for (const std::wstring &a : arguments) {
        if (!optionsEnded && a == L"--") {
            optionsEnded = true;
        } else if (!optionsEnded && a.size() > 2 && a.compare(0, 2, L"--") == 0) {
            options.push_back(a.substr(2));
        } else if (!optionsEnded && (a == L"-h" || a == L"-?" || a == L"/?")) {
            options.push_back(L"help");
        } else if (!optionsEnded && a == L"-v") {
            options.push_back(L"version");
        } else {
            paths.push_back(WinUi::normalizedPath(a).wstring());
        }
    }
    auto isSet = [&options](const wchar_t *name) { return std::find(options.begin(), options.end(), name) != options.end(); };

    for (const std::wstring &o : options) {
        const bool known = o == L"help" || o == L"help-all" || o == L"version" || o == L"install-shell" || o == L"uninstall-shell" ||
                           std::find(kVerbs.begin(), kVerbs.end(), o) != kVerbs.end();
        if (!known) {
            showUsage(TD_ERROR_ICON, Text::arg(T(L"Unknown option '%1'.", L"알 수 없는 옵션 '%1'."), {o}));
            return 1;
        }
    }
    if (isSet(L"help") || isSet(L"help-all")) {
        showUsage(TD_INFORMATION_ICON);
        return 0;
    }
    if (isSet(L"version")) {
        WinUi::showInfo(nullptr, L"Vyra", L"Vyra " VYRA_VERSION_W);
        return 0;
    }

    if (isSet(L"install-shell") || isSet(L"uninstall-shell")) {
        const bool installing = isSet(L"install-shell");
        // The installer's menu belongs to Windows Installer. Removing a
        // portable copy's per-user menu (which may hide it) stays possible.
        if (ShellIntegration::isInstallerManaged() && (installing || !ShellIntegration::hasPortableMenu())) {
            WinUi::showInfo(nullptr, L"Vyra",
                            T(L"Explorer integration is managed by the Vyra installer.\nTo change or remove it, use Windows Installed apps.",
                              L"탐색기 통합은 Vyra 설치 프로그램이 관리합니다.\n바꾸거나 제거하려면 Windows의 설치된 앱을 사용하세요."));
            return 1;
        }
        std::wstring error;
        const bool ok = installing ? ShellIntegration::install(WinUi::executablePath(), Settings::koreanUi(), &error)
                                   : ShellIntegration::uninstall(&error);
        if (!ok) WinUi::showError(nullptr, L"Vyra", error);
        return ok ? 0 : 1;
    }

    std::wstring verb;
    for (const std::wstring &v : kVerbs) {
        if (isSet(v.c_str())) {
            verb = currentVerb(v);
            break;
        }
    }
    // Paths without a verb: files dropped on Vyra.exe, or an "Open with"
    // entry of an older version. Archives are extracted next to themselves,
    // anything else is compressed to .7z.
    if (verb.empty() && !paths.empty()) {
        const bool archives = std::all_of(paths.cbegin(), paths.cend(), [](const std::wstring &p) {
            std::error_code ec;
            return fs::is_regular_file(p, ec) && Actions::isArchivePath(p);
        });
        verb = archives ? L"extract-here" : L"add-7z";
    }
    if (!verb.empty()) {
        const auto collected = collectInvocations(verb, paths);
        if (!collected) return 0; // handed over to the collecting process
        refreshOutdatedShell();
        return finishVerb(runVerb(verb, *collected));
    }

    refreshOutdatedShell();
    SettingsWindow::run(); // VYRA_SCREENSHOT=<dir>: saves the window as a PNG and closes it
    return 0;
}
