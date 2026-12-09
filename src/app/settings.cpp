#include "app/settings.h"

#include "app/winui.h"

#include <windows.h>

#include <cwchar>

namespace {
// Keys of this layout. The 0.2 options dialog stored LZ4 as the 7z method
// whenever it was accepted, so the one-click defaults use their own keys.
const wchar_t *const kRoot = L"Software\\embistel\\Vyra";
const wchar_t *const kQuick = L"quick";
const wchar_t *const kUi = L"ui";

std::wstring keyPath(const wchar_t *group) { return std::wstring(kRoot) + L'\\' + group; }

// Qt's QSettings wrote numbers as REG_DWORD or as text; read either.
int readInt(const wchar_t *group, const wchar_t *name, int fallback)
{
    BYTE data[64]{};
    DWORD size = sizeof(data) - sizeof(wchar_t), type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, keyPath(group).c_str(), name, RRF_RT_REG_DWORD | RRF_RT_REG_SZ, &type, data, &size) != ERROR_SUCCESS)
        return fallback;
    if (type == REG_DWORD) return int(*reinterpret_cast<DWORD *>(data));
    const wchar_t *text = reinterpret_cast<const wchar_t *>(data);
    wchar_t *end = nullptr;
    const long value = std::wcstol(text, &end, 10);
    return end != text ? int(value) : fallback;
}

std::wstring readString(const wchar_t *group, const wchar_t *name)
{
    wchar_t buffer[256]{};
    DWORD size = sizeof(buffer);
    if (RegGetValueW(HKEY_CURRENT_USER, keyPath(group).c_str(), name, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
        return {};
    return buffer;
}

void writeValue(const wchar_t *group, const wchar_t *name, DWORD type, const void *data, DWORD size)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, keyPath(group).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, name, 0, type, static_cast<const BYTE *>(data), size);
    RegCloseKey(key);
}

void writeInt(const wchar_t *group, const wchar_t *name, int value)
{
    const DWORD v = DWORD(value);
    writeValue(group, name, REG_DWORD, &v, sizeof(v));
}

void writeString(const wchar_t *group, const wchar_t *name, const std::wstring &value)
{
    writeValue(group, name, REG_SZ, value.c_str(), DWORD((value.size() + 1) * sizeof(wchar_t)));
}
} // namespace

vyra::CompressOptions Settings::compressOptions(vyra::Format format)
{
    vyra::CompressOptions o;
    o.format = format;
    switch (format) {
    case vyra::Format::SevenZip: o.method = sevenZipMethod(); break;
    case vyra::Format::Zip:
    case vyra::Format::Gzip: o.method = vyra::Method::Deflate; break;
    case vyra::Format::Lz4: o.method = vyra::Method::LZ4; break;
    }
    o.level = 1; // default level: zlib-ng 2 (dynamic Huffman), zstd 1, LZ4 default
    o.backend = engine();
    return o;
}

vyra::Method Settings::sevenZipMethod()
{
    // Zstd: as fast as LZ4 on a many-core CPU and about a third smaller.
    const auto method = vyra::Method(readInt(kQuick, L"method7z", int(vyra::Method::Zstd)));
    return method == vyra::Method::LZ4 ? vyra::Method::LZ4 : vyra::Method::Zstd;
}

void Settings::setSevenZipMethod(vyra::Method method) { writeInt(kQuick, L"method7z", int(method)); }

vyra::BackendKind Settings::engine()
{
    const auto kind = vyra::BackendKind(readInt(kQuick, L"engine", int(vyra::BackendKind::Auto)));
    return kind == vyra::BackendKind::Gpu || kind == vyra::BackendKind::Cpu ? kind : vyra::BackendKind::Auto;
}

void Settings::setEngine(vyra::BackendKind kind) { writeInt(kQuick, L"engine", int(kind)); }

// English unless Korean was chosen ("auto", the Windows display language,
// was the 0.3.0 default and now reads as English too).
std::wstring Settings::language() { return readString(kUi, L"language") == L"ko" ? L"ko" : L"en"; }

void Settings::setLanguage(const std::wstring &code) { writeString(kUi, L"language", code); }

bool Settings::koreanUi() { return language() == L"ko"; }

vyra::fs::path Settings::archivePathFor(const std::vector<vyra::fs::path> &inputs, const std::wstring &extension)
{
    namespace fs = vyra::fs;
    if (inputs.empty()) return fs::path(WinUi::environment(L"USERPROFILE")) / (L"Archive." + extension);
    const fs::path first = WinUi::normalizedPath(inputs.front());
    const fs::path dir = first.parent_path();
    std::error_code ec;
    std::wstring base = inputs.size() == 1 ? (fs::is_directory(first, ec) ? first.filename().wstring() : first.stem().wstring())
                                           : dir.filename().wstring();
    if (base.empty()) base = L"Archive"; // a drive root
    fs::path candidate = dir / (base + L'.' + extension);
    for (int i = 2; fs::exists(candidate, ec); ++i)
        candidate = dir / (base + L" (" + std::to_wstring(i) + L")." + extension);
    return candidate;
}
