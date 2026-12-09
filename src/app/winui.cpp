#include "app/winui.h"

#include "app/resource.h"
#include "app/text.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <wincodec.h>

#include <cmath>

namespace {
template<class T> void release(T *&p)
{
    if (p) p->Release();
    p = nullptr;
}
}

HINSTANCE WinUi::instance() { return GetModuleHandleW(nullptr); }

std::wstring WinUi::executablePath()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring WinUi::environment(const wchar_t *name)
{
    const DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return {};
    std::wstring value(n, L'\0');
    value.resize(GetEnvironmentVariableW(name, value.data(), n));
    return value;
}

vyra::fs::path WinUi::normalizedPath(const vyra::fs::path &path)
{
    std::error_code ec;
    vyra::fs::path p = vyra::fs::absolute(path, ec);
    if (ec) p = path;
    p = p.lexically_normal();
    std::wstring s = p.wstring();
    while (s.size() > 1 && (s.back() == L'\\' || s.back() == L'/') && vyra::fs::path(s) != vyra::fs::path(s).root_path())
        s.pop_back();
    return vyra::fs::path(s);
}

void WinUi::setWindowIcon(HWND window)
{
    const int bigSize = GetSystemMetrics(SM_CXICON), smallSize = GetSystemMetrics(SM_CXSMICON);
    auto load = [](int size) {
        return HICON(LoadImageW(instance(), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, size, size, LR_DEFAULTCOLOR | LR_SHARED));
    };
    SendMessageW(window, WM_SETICON, ICON_BIG, LPARAM(load(bigSize)));
    SendMessageW(window, WM_SETICON, ICON_SMALL, LPARAM(load(smallSize)));
}

void WinUi::setTitleFont(HWND dialog, int id, HFONT &font, double points)
{
    LOGFONTW lf{};
    HFONT base = HFONT(SendMessageW(dialog, WM_GETFONT, 0, 0));
    if (!base || !GetObjectW(base, sizeof(lf), &lf)) SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0);
    const UINT dpi = GetDpiForWindow(dialog);
    lf.lfHeight = -LONG(std::lround(points * (dpi ? dpi : 96) / 72.0));
    lf.lfWidth = 0;
    lf.lfWeight = FW_BOLD;
    HFONT created = CreateFontIndirectW(&lf);
    if (!created) return;
    SendDlgItemMessageW(dialog, id, WM_SETFONT, WPARAM(created), TRUE);
    if (font) DeleteObject(font);
    font = created;
}

int WinUi::ask(HWND owner, const std::wstring &title, const std::wstring &instruction, const std::wstring &content,
               PCWSTR icon, const std::vector<Button> &buttons, const std::wstring &details)
{
    std::vector<TASKDIALOG_BUTTON> list;
    for (const Button &b : buttons) list.push_back({b.id, b.text.c_str()});
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = owner;
    config.hInstance = instance();
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = title.c_str();
    config.pszMainIcon = icon;
    config.pszMainInstruction = instruction.empty() ? nullptr : instruction.c_str();
    config.pszContent = content.empty() ? nullptr : content.c_str();
    config.cButtons = UINT(list.size());
    config.pButtons = list.data();
    config.nDefaultButton = list.empty() ? 0 : list.front().nButtonID;
    if (!details.empty()) {
        config.pszExpandedInformation = details.c_str();
        config.pszExpandedControlText = T(L"Hide details", L"자세히 숨기기");
        config.pszCollapsedControlText = T(L"Show details", L"자세히 보기");
    }
    // Window title and taskbar icon of an ownerless dialog (an Explorer verb).
    config.pfCallback = [](HWND hwnd, UINT msg, WPARAM, LPARAM, LONG_PTR) -> HRESULT {
        if (msg == TDN_CREATED) setWindowIcon(hwnd);
        return S_OK;
    };
    int chosen = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&config, &chosen, nullptr, nullptr))) {
        // Without comctl32 v6 (no manifest): a plain message box.
        std::wstring text = instruction.empty() ? content : instruction + L"\n\n" + content;
        if (!details.empty()) text += L"\n\n" + details;
        MessageBoxW(owner, text.c_str(), title.c_str(), icon == TD_ERROR_ICON ? MB_ICONERROR : MB_ICONINFORMATION);
        return buttons.empty() ? IDOK : buttons.front().id;
    }
    return chosen;
}

void WinUi::showError(HWND owner, const std::wstring &title, const std::wstring &message)
{
    ask(owner, title, {}, message, TD_ERROR_ICON, {{IDOK, T(L"OK", L"확인")}});
}

void WinUi::showInfo(HWND owner, const std::wstring &title, const std::wstring &message)
{
    ask(owner, title, {}, message, TD_INFORMATION_ICON, {{IDOK, T(L"OK", L"확인")}});
}

bool WinUi::saveWindowPng(HWND window, const vyra::fs::path &file)
{
    RECT rc{};
    GetWindowRect(window, &rc);
    const int width = rc.right - rc.left, height = rc.bottom - rc.top;
    if (width <= 0 || height <= 0) return false;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!bitmap) {
        DeleteDC(dc);
        return false;
    }
    HGDIOBJ old = SelectObject(dc, bitmap);
    PrintWindow(window, dc, PW_RENDERFULLCONTENT);
    SelectObject(dc, old);
    DeleteDC(dc);
    // PNG takes BGRA, not BGRX: an opaque alpha channel.
    auto *pixel = static_cast<BYTE *>(bits);
    for (std::size_t i = 0, n = std::size_t(width) * std::size_t(height); i < n; ++i) pixel[i * 4 + 3] = 0xFF;
    // Only the visible frame: GetWindowRect includes the invisible resize
    // borders, which print black.
    RECT visible = rc;
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible))) ||
        !IntersectRect(&visible, &visible, &rc))
        visible = rc;
    const int left = visible.left - rc.left, top = visible.top - rc.top;
    const int outWidth = visible.right - visible.left, outHeight = visible.bottom - visible.top;
    const UINT stride = UINT(width) * 4;
    BYTE *first = pixel + std::size_t(top) * stride + std::size_t(left) * 4;

    bool ok = false;
    IWICImagingFactory *factory = nullptr;
    IWICStream *stream = nullptr;
    IWICBitmapEncoder *encoder = nullptr;
    IWICBitmapFrameEncode *frame = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
        SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(UINT(outWidth), UINT(outHeight)))) {
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        ok = SUCCEEDED(frame->SetPixelFormat(&format)) && format == GUID_WICPixelFormat32bppBGRA &&
             SUCCEEDED(frame->WritePixels(UINT(outHeight), stride, stride * UINT(outHeight - 1) + UINT(outWidth) * 4, first)) &&
             SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    }
    release(frame);
    release(encoder);
    release(stream);
    release(factory);
    DeleteObject(bitmap);
    return ok;
}
