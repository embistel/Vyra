#include "platform/shellintegration.h"

#include <windows.h>
#include <shlobj.h>

#include <vector>

namespace {
const std::wstring kClasses = L"Software\\Classes\\";
const std::wstring kProgId = L"Vyra.Archive";
// Version of the verbs and file types below; bump it when they change so
// isOutdated() lets existing installs pick the change up.
const std::wstring kLayoutValue = L"VyraLayout";
const std::wstring kInstallerValue = L"VyraInstaller"; // "msi" on menus the MSI wrote
constexpr int kLayout = 4; // 2: gz / tgz / lz4; 3: one-click verbs only, no "Open with"; 4: shorter .zip verb
const std::vector<std::wstring> kArchiveExtensions = {L".7z", L".zip", L".gz", L".tgz", L".lz4"};
// First compress verb, whose command names the registered executable:
// layouts 3-4 and layouts 1-2.
const std::vector<std::wstring> kFirstVerbCommands = {L"*\\shell\\Vyra\\shell\\10add7z\\command",
                                                      L"*\\shell\\Vyra\\shell\\10compress\\command"};
// Keys owned by Vyra (removed on install and uninstall), relative to
// Software\Classes. The last two only exist on menus of layout 1-2.
const std::vector<std::wstring> kOwnedKeys = {
    L"*\\shell\\Vyra",
    L"Directory\\shell\\Vyra",
    L"SystemFileAssociations\\.7z\\shell\\VyraExtract",
    L"SystemFileAssociations\\.zip\\shell\\VyraExtract",
    L"SystemFileAssociations\\.gz\\shell\\VyraExtract",
    L"SystemFileAssociations\\.tgz\\shell\\VyraExtract",
    L"SystemFileAssociations\\.lz4\\shell\\VyraExtract",
    L"Vyra.Archive",
    L"Applications\\Vyra.exe",
};

std::wstring registryError(const wchar_t *what, LONG result, const std::wstring &path)
{
    return std::wstring(what) + L" (" + std::to_wstring(result) + L"): " + path;
}

bool setValue(const std::wstring &subkey, const std::wstring &name, const std::wstring &value, std::wstring *error)
{
    const std::wstring path = kClasses + subkey;
    HKEY key = nullptr;
    LONG result = RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (result == ERROR_SUCCESS) {
        result = RegSetValueExW(key, name.empty() ? nullptr : name.c_str(), 0, REG_SZ,
                                reinterpret_cast<const BYTE *>(value.c_str()), DWORD((value.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
    }
    if (result != ERROR_SUCCESS && error) *error = registryError(L"Registry write failed", result, path);
    return result == ERROR_SUCCESS;
}

bool removeTree(const std::wstring &subkey, std::wstring *error)
{
    const std::wstring path = kClasses + subkey;
    const LONG result = RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND) {
        if (error) *error = registryError(L"Registry delete failed", result, path);
        return false;
    }
    return true;
}

void removeValue(const std::wstring &subkey, const std::wstring &name)
{
    const std::wstring path = kClasses + subkey;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return;
    RegDeleteValueW(key, name.c_str());
    RegCloseKey(key);
}

std::wstring readValue(const std::wstring &subkey, const std::wstring &name, HKEY root = HKEY_CURRENT_USER)
{
    const std::wstring path = kClasses + subkey;
    wchar_t buffer[2048];
    DWORD size = sizeof(buffer);
    if (RegGetValueW(root, path.c_str(), name.empty() ? nullptr : name.c_str(), RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
        return {};
    return buffer;
}

bool keyExists(HKEY root, const std::wstring &subkey)
{
    HKEY key = nullptr;
    const std::wstring path = kClasses + subkey;
    const LONG result = RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &key);
    if (key) RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

std::wstring nativeSeparators(std::wstring path)
{
    for (wchar_t &c : path)
        if (c == L'/') c = L'\\';
    return path;
}

bool sameFile(const std::wstring &a, const std::wstring &b)
{
    return !a.empty() && CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

struct Verb {
    std::wstring key;
    std::wstring text;
    std::wstring arguments;
};

bool addCascade(const std::wstring &base, const std::wstring &title, const std::wstring &icon, const std::vector<Verb> &verbs,
                const std::wstring &quotedExe, std::wstring *error)
{
    bool ok = setValue(base, L"MUIVerb", title, error);
    ok &= setValue(base, L"Icon", icon, error);
    ok &= setValue(base, L"SubCommands", std::wstring(), error);
    for (const Verb &v : verbs) {
        const std::wstring key = base + L"\\shell\\" + v.key;
        ok &= setValue(key, L"MUIVerb", v.text, error);
        ok &= setValue(key + L"\\command", {}, quotedExe + L' ' + v.arguments, error);
    }
    return ok;
}
} // namespace

bool ShellIntegration::install(const std::wstring &executable, bool korean, std::wstring *error)
{
    if (error) error->clear();
    // Start from a clean state so renamed verbs and the "Open with" entries
    // of older versions disappear.
    for (const std::wstring &key : kOwnedKeys) removeTree(key, nullptr);
    for (const std::wstring &ext : kArchiveExtensions) removeValue(ext + L"\\OpenWithProgids", kProgId);
    const std::wstring exe = nativeSeparators(executable);
    const std::wstring quoted = L'"' + exe + L'"';
    const std::wstring appIcon = quoted + L",0";
    const std::wstring archiveIcon = quoted + L",1";
    auto t = [korean](const wchar_t *en, const wchar_t *ko) { return std::wstring(korean ? ko : en); };

    // A multi-selection becomes one archive next to it (singleinstance.cpp).
    const std::vector<Verb> compressVerbs = {
        {L"10add7z", t(L"Compress to .7z", L"7z로 압축"), L"--add-7z \"%1\""},
        {L"20addzip", t(L"Compress to .zip", L"ZIP으로 압축"), L"--add-zip \"%1\""},
    };
    const std::vector<Verb> extractVerbs = {
        {L"10here", t(L"Extract Here", L"여기에 풀기"), L"--extract-here \"%1\""},
        {L"20folder", t(L"Extract to Folder", L"폴더를 만들어 풀기"), L"--extract-folder \"%1\""},
        {L"30test", t(L"Test Archive", L"압축 파일 테스트"), L"--test \"%1\""},
    };
    bool ok = true;
    ok &= addCascade(L"*\\shell\\Vyra", L"Vyra", appIcon, compressVerbs, quoted, error);
    ok &= addCascade(L"Directory\\shell\\Vyra", L"Vyra", appIcon, compressVerbs, quoted, error);
    ok &= setValue(L"*\\shell\\Vyra", kLayoutValue, std::to_wstring(kLayout), error);
    for (const std::wstring &ext : kArchiveExtensions)
        ok &= addCascade(L"SystemFileAssociations\\" + ext + L"\\shell\\VyraExtract", t(L"Vyra Extract", L"Vyra 압축 풀기"),
                         archiveIcon, extractVerbs, quoted, error);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

bool ShellIntegration::uninstall(std::wstring *error)
{
    if (error) error->clear();
    bool ok = true;
    for (const std::wstring &key : kOwnedKeys) ok &= removeTree(key, error);
    for (const std::wstring &ext : kArchiveExtensions) removeValue(ext + L"\\OpenWithProgids", kProgId);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

bool ShellIntegration::isInstalled() { return keyExists(HKEY_CURRENT_USER, L"*\\shell\\Vyra"); }
bool ShellIntegration::isMachineInstalled() { return keyExists(HKEY_LOCAL_MACHINE, L"*\\shell\\Vyra"); }

bool ShellIntegration::isInstallerManaged()
{
    return isMachineInstalled() || readValue(L"*\\shell\\Vyra", kInstallerValue) == L"msi";
}

bool ShellIntegration::hasPortableMenu()
{
    return isInstalled() && readValue(L"*\\shell\\Vyra", kInstallerValue).empty();
}

bool ShellIntegration::isOutdated(const std::wstring &executable)
{
    // Only the app's own menu: an MSI menu is updated by the next MSI.
    if (!hasPortableMenu() || readValue(L"*\\shell\\Vyra", kLayoutValue) == std::to_wstring(kLayout)) return false;
    return isRegisteredExecutable(executable);
}

std::wstring ShellIntegration::registeredExecutable()
{
    for (const std::wstring &key : kFirstVerbCommands) {
        const std::wstring command = readValue(key, {});
        // "<exe>" --verb "%1"
        if (!command.empty() && command.front() == L'"') {
            const std::size_t end = command.find(L'"', 1);
            if (end != std::wstring::npos && end > 1) return command.substr(1, end - 1);
        }
    }
    return {};
}

bool ShellIntegration::isRegisteredExecutable(const std::wstring &executable)
{
    return sameFile(registeredExecutable(), nativeSeparators(executable));
}
