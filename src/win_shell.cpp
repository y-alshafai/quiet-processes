#include "language.hpp"
#include "win_shell.hpp"
#include "win_processes.hpp"

#include <commdlg.h>
#include <exdisp.h>
#include <servprov.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlobj.h>
#include <shlguid.h>

#include <cstring>

namespace qp {
namespace {

struct Apartment {
    HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(initialized)) CoUninitialize(); }
};

template<class T>
struct Interface {
    T* pointer = nullptr;
    ~Interface() { if (pointer) pointer->Release(); }
    T* operator->() const { return pointer; }
    void** out() { return reinterpret_cast<void**>(&pointer); }
};

// Use the interactive desktop shell for launches from administrator mode.
bool open_from_explorer(const std::wstring& target) {
    Interface<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_IShellWindows, windows.out())))
        return false;
    VARIANT location{}, empty{};
    location.vt = VT_I4;
    location.lVal = CSIDL_DESKTOP;
    long desktop = 0;
    Interface<IDispatch> dispatch;
    if (windows->FindWindowSW(&location, &empty, SWC_DESKTOP, &desktop, SWFO_NEEDDISPATCH,
                              &dispatch.pointer) != S_OK)
        return false;
    Interface<IServiceProvider> provider;
    Interface<IShellBrowser> browser;
    Interface<IShellView> view;
    Interface<IShellFolderViewDual> folder;
    Interface<IDispatch> application;
    Interface<IShellDispatch2> shell;
    if (FAILED(dispatch->QueryInterface(IID_IServiceProvider, provider.out())) ||
        FAILED(provider->QueryService(SID_STopLevelBrowser, IID_IShellBrowser, browser.out())) ||
        FAILED(browser->QueryActiveShellView(&view.pointer)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_IShellFolderViewDual, folder.out())) ||
        FAILED(folder->get_Application(&application.pointer)) ||
        FAILED(application->QueryInterface(IID_IShellDispatch2, shell.out())))
        return false;
    const BSTR file = SysAllocString(target.c_str());
    if (!file)
        return false;
    VARIANT show{};
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    const HRESULT result = shell->ShellExecute(file, empty, empty, empty, show);
    SysFreeString(file);
    return SUCCEEDED(result);
}

} // namespace

int message(HWND owner, const wchar_t* text, const wchar_t* caption, UINT flags) {
    if (language() == Language::Arabic)
        flags |= MB_RTLREADING | MB_RIGHT;
    return MessageBoxW(owner, text, caption, flags);
}

bool confirm_end_process(HWND owner, const Process& process) {
    auto prompt = qp::tr(L"End ") + process.name + qp::tr(L" (PID ") + std::to_wstring(process.pid) +
        qp::tr(L") immediately? Unsaved work in this process can be lost.");
    if (process.group == Group::System)
        prompt += qp::tr(L"\r\n\r\nEnding this system process can interrupt Windows or other apps.");
    return message(owner, prompt.c_str(), qp::tr(L"End process"),
                       MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

bool open_in_shell(HWND owner, const std::wstring& target, bool elevated) {
    const Apartment apartment;
    if (elevated)
        return open_from_explorer(target);
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_FLAG_NO_UI;
    request.hwnd = owner;
    request.lpFile = target.c_str();
    request.lpVerb = L"open";
    request.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&request) != FALSE;
}

bool reveal_file(const std::wstring& file) {
    const Apartment apartment;
    PIDLIST_ABSOLUTE item = nullptr;
    if (FAILED(SHParseDisplayName(file.c_str(), nullptr, &item, 0, nullptr)))
        return false;
    const HRESULT result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    CoTaskMemFree(item);
    return SUCCEEDED(result);
}

bool copy_text(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner))
        return false;
    const auto bytes = (text.size() + 1) * sizeof(wchar_t);
    const HGLOBAL storage = GlobalAlloc(GMEM_MOVEABLE, bytes);
    auto* data = storage ? GlobalLock(storage) : nullptr;
    bool copied = false;
    if (data) {
        std::memcpy(data, text.c_str(), bytes);
        GlobalUnlock(storage);
        copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, storage);
    }
    if (storage && !copied)
        GlobalFree(storage);
    CloseClipboard();
    return copied;
}

std::wstring choose_executable(HWND owner) {
    std::wstring path(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrTitle = qp::tr(L"Run an application");
    dialog.lpstrFilter = qp::tr(L"Windows applications (*.exe)\0*.exe\0\0");
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&dialog))
        return {};
    path.resize(std::char_traits<wchar_t>::length(path.c_str()));
    return path;
}

std::wstring process_search_url(const std::wstring& executable) {
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, executable.c_str(),
                                        -1, nullptr, 0, nullptr, nullptr);
    if (size < 2)
        return {};
    std::string utf8(static_cast<std::size_t>(size), '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, executable.c_str(), -1,
                             utf8.data(), size, nullptr, nullptr))
        return {};
    constexpr wchar_t digits[] = L"0123456789ABCDEF";
    std::wstring url = L"https://www.google.com/search?q=";
    for (const unsigned char byte : utf8) {
        if (!byte)
            break;
        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
            (byte >= '0' && byte <= '9') || byte == '.' || byte == '-' || byte == '_') {
            url += static_cast<wchar_t>(byte);
        } else {
            url += L'%';
            url += digits[byte >> 4];
            url += digits[byte & 15];
        }
    }
    return url + L"+Windows+process";
}

} // namespace qp
