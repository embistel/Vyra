#pragma once

#include <string>

// Windows Explorer integration for the current user (HKCU, no admin rights):
//  * every file and folder: "Vyra" cascade -> Compress to .7z, Compress to
//    .zip (one archive next to the selection, no dialog)
//  * .7z / .zip / .gz / .tgz / .lz4 files: "Vyra Extract" cascade -> Extract
//    Here, Extract to "<name>\", Test
// Vyra registers no "Open with" entry and never takes over double-click: it
// has no archive viewer. install() removes the entries older versions added.
//
// The MSI (installer/Product.wxs) writes the same keys to HKLM (per machine)
// or HKCU (per user) and marks them with VyraInstaller=msi. Those belong to
// Windows Installer: install()/uninstall() below are only for the app's own
// per-user menu (portable copies).
namespace ShellIntegration {
bool install(const std::wstring &executable, bool korean, std::wstring *error = nullptr);
bool uninstall(std::wstring *error = nullptr);
bool isInstalled();          // any per-user (HKCU) menu
bool isMachineInstalled();   // the per-machine MSI's menu (HKLM)
bool isInstallerManaged();   // the menu comes from the MSI (per machine or per user)
// A per-user menu written by a portable copy of Vyra. It hides an MSI
// menu of the same name (HKCU wins over HKLM).
bool hasPortableMenu();
// Installed for `executable` by an older version whose menus differ from the
// current ones (install() refreshes it). Another copy's integration is not
// this executable's to change.
bool isOutdated(const std::wstring &executable);
// The executable the per-user menu runs, or "" when there is none.
std::wstring registeredExecutable();
// The per-user menu runs `executable` (compared case-insensitively).
bool isRegisteredExecutable(const std::wstring &executable);
}
