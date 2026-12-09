#include "app/actions.h"

#include "app/progressdialog.h"
#include "app/settings.h"
#include "app/text.h"
#include "app/winui.h"

#include <commctrl.h>

#include <algorithm>
#include <cwctype>
#include <set>

namespace fs = vyra::fs;

namespace {
void reportProblems(const std::wstring &title, const JobOutcome &outcome)
{
    if (outcome.cancelled) return;
    if (!outcome.ok) {
        WinUi::showError(nullptr, title, outcome.error);
        return;
    }
    const auto &warnings = outcome.result.warnings;
    if (warnings.empty()) return;
    std::wstring first, all;
    for (std::size_t i = 0; i < warnings.size() && i < 25; ++i) {
        const std::wstring line = Text::widen(warnings[i]);
        if (i < 5) first += (i ? L"\n" : L"") + line;
        all += (i ? L"\n" : L"") + line;
    }
    if (warnings.size() > 25) all += L"\n" + Text::arg(T(L"… and %1 more", L"… 외 %1개"), {Text::number(warnings.size() - 25)});
    WinUi::ask(nullptr, title,
               Text::arg(T(L"Finished with %1 problem(s).", L"%1개의 문제와 함께 완료되었습니다."), {Text::number(warnings.size())}),
               first, TD_WARNING_ICON, {{IDOK, T(L"OK", L"확인")}}, warnings.size() > 5 ? all : std::wstring());
}

// Asks once when the extraction would replace existing files.
// Returns false when the user cancels.
bool confirmOverwrite(const fs::path &archive, const fs::path &destination, bool &overwrite)
{
    overwrite = true;
    // A folder that does not exist yet holds nothing to replace (Extract to
    // Folder, or Extract Here into a folder named after the archive): no
    // listing, no look-up per file.
    std::error_code ec;
    if (!fs::exists(destination, ec)) return true;
    vyra::ArchiveListing listing;
    try {
        listing = vyra::listArchive(archive);
    } catch (const std::exception &) {
        return true; // the extraction itself will report the problem
    }
    int existing = 0;
    for (const vyra::Entry &e : listing.entries) {
        if (e.directory) continue;
        const fs::path rel = vyra::safeRelativePath(e.path);
        if (!rel.empty() && fs::exists(destination / rel, ec)) ++existing;
        if (existing >= 10000) break;
    }
    if (existing == 0) return true;
    constexpr int kReplace = 100, kKeep = 101;
    const int choice = WinUi::ask(nullptr, T(L"Files already exist", L"파일이 이미 있습니다"), {},
                                  Text::arg(T(L"%1 file(s) already exist in\n%2", L"다음 위치에 이미 %1개의 파일이 있습니다.\n%2"),
                                            {Text::number(std::uint64_t(existing)), destination.wstring()}),
                                  TD_WARNING_ICON,
                                  {{kReplace, T(L"Replace all", L"모두 덮어쓰기")},
                                   {kKeep, T(L"Keep existing", L"기존 파일 유지")},
                                   {IDCANCEL, T(L"Cancel", L"취소")}});
    if (choice == kReplace) return true;
    if (choice == kKeep) {
        overwrite = false;
        return true;
    }
    return false;
}

fs::path runCompress(const std::vector<fs::path> &inputs, const fs::path &archive, const vyra::CompressOptions &options)
{
    const std::wstring title = T(L"Compressing", L"압축 중");
    const JobOutcome outcome = ProgressDialog::run(title, archive.wstring(), [inputs, archive, options](const vyra::ProgressCallback &progress) {
        return vyra::createArchive(archive, inputs, options, progress);
    });
    reportProblems(title, outcome);
    return outcome.ok ? archive : fs::path();
}

std::wstring lower(std::wstring s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
    return s;
}
} // namespace

bool Actions::compressEach(const std::vector<fs::path> &inputs, const vyra::CompressOptions &options)
{
    if (inputs.empty()) return false;
    const std::wstring title = T(L"Compressing", L"압축 중");
    const std::wstring what = Text::arg(T(L"Each file → .%1 next to it", L"각 파일을 같은 위치에 .%1로"),
                                        {Text::widen(vyra::formatName(options.format))});
    const JobOutcome outcome = ProgressDialog::run(title, what, [inputs, options](const vyra::ProgressCallback &progress) {
        return vyra::compressEachFile(inputs, options, progress);
    });
    reportProblems(title, outcome);
    return outcome.ok;
}

fs::path Actions::compressQuick(const std::vector<fs::path> &inputs, vyra::Format format)
{
    if (inputs.empty()) return {};
    const fs::path archive = Settings::archivePathFor(inputs, Text::widen(vyra::formatName(format)));
    return runCompress(inputs, archive, Settings::compressOptions(format));
}

bool Actions::extract(const fs::path &archive, const fs::path &destination)
{
    bool overwrite = true;
    if (!confirmOverwrite(archive, destination, overwrite)) return false;
    vyra::ExtractOptions options;
    options.overwrite = overwrite;
    const std::wstring title = T(L"Extracting", L"압축 푸는 중");
    const JobOutcome outcome = ProgressDialog::run(title, archive.filename().wstring() + L"  →  " + destination.wstring(),
                                                   [archive, destination, options](const vyra::ProgressCallback &progress) {
                                                       return vyra::extractArchive(archive, destination, options, progress);
                                                   });
    reportProblems(title, outcome);
    return outcome.ok && outcome.result.warnings.empty();
}

bool Actions::test(const fs::path &archive)
{
    vyra::ExtractOptions options;
    options.testOnly = true;
    const std::wstring title = T(L"Testing", L"테스트 중");
    const JobOutcome outcome = ProgressDialog::run(title, archive.filename().wstring(), [archive, options](const vyra::ProgressCallback &progress) {
        return vyra::extractArchive(archive, {}, options, progress);
    });
    if (outcome.ok && outcome.result.warnings.empty()) {
        WinUi::showInfo(nullptr, title,
                        Text::arg(T(L"No errors found.\n\n%1\n%2 files · %3 · %4 s\n%5", L"오류가 없습니다.\n\n%1\n파일 %2개 · %3 · %4초\n%5"),
                                  {archive.filename().wstring(), Text::number(outcome.result.files),
                                   Text::formatSize(outcome.result.inputBytes), Text::fixed(outcome.result.seconds, 2),
                                   Text::widen(outcome.result.backend)}));
        return true;
    }
    reportProblems(title, outcome);
    return false;
}

fs::path Actions::folderDestination(const fs::path &archive)
{
    const fs::path base = archive.parent_path() / archive.stem();
    // A file of that name (the original next to its .gz) cannot become the folder.
    fs::path folder = base;
    std::error_code ec;
    for (int i = 2; fs::exists(folder, ec) && !fs::is_directory(folder, ec); ++i)
        folder = fs::path(base.wstring() + L" (" + std::to_wstring(i) + L")");
    return folder;
}

fs::path Actions::smartDestination(const fs::path &archive)
{
    try {
        const vyra::ArchiveListing listing = vyra::listArchive(archive);
        std::set<std::string> top;
        for (const vyra::Entry &e : listing.entries) {
            top.insert(e.path.substr(0, e.path.find('/')));
            if (top.size() > 1) break;
        }
        if (top.size() == 1) return archive.parent_path();
    } catch (const std::exception &) {
    }
    return folderDestination(archive);
}

bool Actions::isArchivePath(const fs::path &path)
{
    const std::wstring ext = lower(path.extension().wstring());
    return ext == L".7z" || ext == L".zip" || ext == L".gz" || ext == L".tgz" || ext == L".lz4";
}
