#include "platform/shellintegration.h"

#ifdef Q_OS_WIN
#include <QDir>
#include <QStringList>

#include <windows.h>
#include <shlobj.h>

namespace {
const QString kClasses = QStringLiteral("Software\\Classes\\");
const QString kProgId = QStringLiteral("Vyra.Archive");
// Version of the verbs and file types below; bump it when they change so
// isOutdated() lets existing installs pick the change up.
const QString kLayoutValue = QStringLiteral("VyraLayout");
const QString kInstallerValue = QStringLiteral("VyraInstaller"); // "msi" on menus the MSI wrote
constexpr int kLayout = 3; // 2: gz / tgz / lz4; 3: one-click verbs only, no "Open with"
const QStringList kArchiveExtensions = {QStringLiteral(".7z"), QStringLiteral(".zip"), QStringLiteral(".gz"),
                                        QStringLiteral(".tgz"), QStringLiteral(".lz4")};
// First compress verb, whose command names the registered executable:
// layout 3 and layouts 1-2.
const QStringList kFirstVerbCommands = {QStringLiteral("*\\shell\\Vyra\\shell\\10add7z\\command"),
                                        QStringLiteral("*\\shell\\Vyra\\shell\\10compress\\command")};
// Keys owned by Vyra (removed on install and uninstall), relative to
// Software\Classes. The last two only exist on menus of layout 1-2.
const QStringList kOwnedKeys = {
    QStringLiteral("*\\shell\\Vyra"),
    QStringLiteral("Directory\\shell\\Vyra"),
    QStringLiteral("SystemFileAssociations\\.7z\\shell\\VyraExtract"),
    QStringLiteral("SystemFileAssociations\\.zip\\shell\\VyraExtract"),
    QStringLiteral("SystemFileAssociations\\.gz\\shell\\VyraExtract"),
    QStringLiteral("SystemFileAssociations\\.tgz\\shell\\VyraExtract"),
    QStringLiteral("SystemFileAssociations\\.lz4\\shell\\VyraExtract"),
    QStringLiteral("Vyra.Archive"),
    QStringLiteral("Applications\\Vyra.exe"),
};

bool setValue(const QString &subkey, const QString &name, const QString &value, QString *error)
{
    const QString path = kClasses + subkey;
    HKEY key = nullptr;
    LONG result = RegCreateKeyExW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(path.utf16()), 0, nullptr, 0,
                                  KEY_WRITE, nullptr, &key, nullptr);
    if (result == ERROR_SUCCESS) {
        result = RegSetValueExW(key, name.isEmpty() ? nullptr : reinterpret_cast<LPCWSTR>(name.utf16()), 0, REG_SZ,
                                reinterpret_cast<const BYTE *>(value.utf16()), DWORD((value.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
    }
    if (result != ERROR_SUCCESS && error) *error = QStringLiteral("Registry write failed (%1): %2").arg(result).arg(path);
    return result == ERROR_SUCCESS;
}

bool removeTree(const QString &subkey, QString *error)
{
    const QString path = kClasses + subkey;
    const LONG result = RegDeleteTreeW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(path.utf16()));
    if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND) {
        if (error) *error = QStringLiteral("Registry delete failed (%1): %2").arg(result).arg(path);
        return false;
    }
    return true;
}

bool removeValue(const QString &subkey, const QString &name)
{
    const QString path = kClasses + subkey;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(path.utf16()), 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return true;
    RegDeleteValueW(key, reinterpret_cast<LPCWSTR>(name.utf16()));
    RegCloseKey(key);
    return true;
}

QString readValue(const QString &subkey, const QString &name, HKEY root = HKEY_CURRENT_USER)
{
    const QString path = kClasses + subkey;
    wchar_t buffer[2048];
    DWORD size = sizeof(buffer);
    if (RegGetValueW(root, reinterpret_cast<LPCWSTR>(path.utf16()),
                     name.isEmpty() ? nullptr : reinterpret_cast<LPCWSTR>(name.utf16()), RRF_RT_REG_SZ, nullptr, buffer,
                     &size) != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(buffer);
}

bool keyExists(HKEY root, const QString &subkey)
{
    HKEY key = nullptr;
    const QString path = kClasses + subkey;
    const LONG result = RegOpenKeyExW(root, reinterpret_cast<LPCWSTR>(path.utf16()), 0, KEY_READ, &key);
    if (key) RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

struct Verb {
    QString key;
    QString text;
    QString arguments;
};

bool addCascade(const QString &base, const QString &title, const QString &icon, const QList<Verb> &verbs,
                const QString &quotedExe, QString *error)
{
    bool ok = setValue(base, QStringLiteral("MUIVerb"), title, error);
    ok &= setValue(base, QStringLiteral("Icon"), icon, error);
    ok &= setValue(base, QStringLiteral("SubCommands"), QString(), error);
    for (const Verb &v : verbs) {
        const QString key = base + QStringLiteral("\\shell\\") + v.key;
        ok &= setValue(key, QStringLiteral("MUIVerb"), v.text, error);
        ok &= setValue(key + QStringLiteral("\\command"), {}, quotedExe + u' ' + v.arguments, error);
    }
    return ok;
}
} // namespace

bool ShellIntegration::install(const QString &executable, bool korean, QString *error)
{
    if (error) error->clear();
    // Start from a clean state so renamed verbs and the "Open with" entries
    // of older versions disappear.
    for (const QString &key : kOwnedKeys) removeTree(key, nullptr);
    for (const QString &ext : kArchiveExtensions) removeValue(ext + QStringLiteral("\\OpenWithProgids"), kProgId);
    const QString exe = QDir::toNativeSeparators(executable);
    const QString quoted = u'"' + exe + u'"';
    const QString appIcon = quoted + QStringLiteral(",0");
    const QString archiveIcon = quoted + QStringLiteral(",1");
    auto t = [korean](const char *en, const char *ko) { return korean ? QString::fromUtf8(ko) : QString::fromUtf8(en); };

    // A multi-selection becomes one archive next to it (singleinstance.cpp).
    const QList<Verb> compressVerbs = {
        {QStringLiteral("10add7z"), t("Compress to .7z", "7z로 압축"), QStringLiteral("--add-7z \"%1\"")},
        {QStringLiteral("20addzip"), t("Compress to .zip (opens anywhere)", "ZIP으로 압축 (어디서나 열림)"), QStringLiteral("--add-zip \"%1\"")},
    };
    const QList<Verb> extractVerbs = {
        {QStringLiteral("10here"), t("Extract Here", "여기에 풀기"), QStringLiteral("--extract-here \"%1\"")},
        {QStringLiteral("20folder"), t("Extract to Folder", "폴더를 만들어 풀기"), QStringLiteral("--extract-folder \"%1\"")},
        {QStringLiteral("30test"), t("Test Archive", "압축 파일 테스트"), QStringLiteral("--test \"%1\"")},
    };
    bool ok = true;
    ok &= addCascade(QStringLiteral("*\\shell\\Vyra"), QStringLiteral("Vyra"), appIcon, compressVerbs, quoted, error);
    ok &= addCascade(QStringLiteral("Directory\\shell\\Vyra"), QStringLiteral("Vyra"), appIcon, compressVerbs, quoted, error);
    ok &= setValue(QStringLiteral("*\\shell\\Vyra"), kLayoutValue, QString::number(kLayout), error);
    for (const QString &ext : kArchiveExtensions)
        ok &= addCascade(QStringLiteral("SystemFileAssociations\\") + ext + QStringLiteral("\\shell\\VyraExtract"),
                         t("Vyra Extract", "Vyra 압축 풀기"), archiveIcon, extractVerbs, quoted, error);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

bool ShellIntegration::uninstall(QString *error)
{
    if (error) error->clear();
    bool ok = true;
    for (const QString &key : kOwnedKeys) ok &= removeTree(key, error);
    for (const QString &ext : kArchiveExtensions) removeValue(ext + QStringLiteral("\\OpenWithProgids"), kProgId);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

bool ShellIntegration::isInstalled() { return keyExists(HKEY_CURRENT_USER, QStringLiteral("*\\shell\\Vyra")); }
bool ShellIntegration::isMachineInstalled() { return keyExists(HKEY_LOCAL_MACHINE, QStringLiteral("*\\shell\\Vyra")); }

bool ShellIntegration::isInstallerManaged()
{
    return isMachineInstalled() || readValue(QStringLiteral("*\\shell\\Vyra"), kInstallerValue) == QStringLiteral("msi");
}

bool ShellIntegration::hasPortableMenu()
{
    return isInstalled() && readValue(QStringLiteral("*\\shell\\Vyra"), kInstallerValue).isEmpty();
}

bool ShellIntegration::isOutdated(const QString &executable)
{
    // Only the app's own menu: an MSI menu is updated by the next MSI.
    if (!hasPortableMenu() || readValue(QStringLiteral("*\\shell\\Vyra"), kLayoutValue) == QString::number(kLayout)) return false;
    return registeredExecutable().compare(QDir::toNativeSeparators(executable), Qt::CaseInsensitive) == 0;
}

QString ShellIntegration::registeredExecutable()
{
    for (const QString &key : kFirstVerbCommands) {
        const QString command = readValue(key, {});
        // "<exe>" --verb "%1"
        if (command.startsWith(u'"')) {
            const qsizetype end = command.indexOf(u'"', 1);
            if (end > 1) return command.mid(1, end - 1);
        }
    }
    return {};
}

#else
bool ShellIntegration::install(const QString &, bool, QString *error)
{
    if (error) *error = QStringLiteral("Explorer integration is only available on Windows.");
    return false;
}
bool ShellIntegration::uninstall(QString *error)
{
    if (error) *error = QStringLiteral("Explorer integration is only available on Windows.");
    return false;
}
bool ShellIntegration::isInstalled() { return false; }
bool ShellIntegration::isMachineInstalled() { return false; }
bool ShellIntegration::isOutdated(const QString &) { return false; }
QString ShellIntegration::registeredExecutable() { return {}; }
bool ShellIntegration::isInstallerManaged() { return false; }
bool ShellIntegration::hasPortableMenu() { return false; }
#endif
