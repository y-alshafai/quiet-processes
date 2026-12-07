#include "language.hpp"
#include "win_diagnostics.hpp"

#include <windows.h>
#include <mscat.h>
#include <shlobj.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <memory>
#include <vector>

namespace qp {
namespace {

struct Verification {
    LONG status = TRUST_E_NOSIGNATURE;
    std::wstring signer;
};

Verification verify(WINTRUST_DATA data) {
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    const LONG status = WinVerifyTrust(nullptr, &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    struct CloseTrust {
        GUID& action;
        WINTRUST_DATA& data;
        ~CloseTrust() { WinVerifyTrust(nullptr, &action, &data); }
    } close{action, data};
    Verification result{status, {}};
    if (status != ERROR_SUCCESS)
        return result;
    const auto* chain = WTHelperProvDataFromStateData(data.hWVTStateData);
    if (chain && chain->csSigners && chain->pasSigners && chain->pasSigners[0].csCertChain) {
        const auto* certificate = chain->pasSigners[0].pasCertChain[0].pCert;
        if (certificate) {
            std::array<wchar_t, 512> name{};
            if (CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr,
                                   name.data(), static_cast<DWORD>(name.size())) > 1)
                result.signer = name.data();
        }
    }
    return result;
}

Verification verify_catalog(HANDLE file, const std::wstring& path, const wchar_t* algorithm) {
    HCATADMIN admin = nullptr;
    if (!CryptCATAdminAcquireContext2(&admin, nullptr, algorithm, nullptr, 0))
        return {};
    struct CloseCatalog {
        HCATADMIN admin;
        HCATINFO catalog = nullptr;
        ~CloseCatalog() {
            if (catalog) CryptCATAdminReleaseCatalogContext(admin, catalog, 0);
            CryptCATAdminReleaseContext(admin, 0);
        }
    } cleanup{admin};
    std::array<BYTE, 64> hash{};
    DWORD size = static_cast<DWORD>(hash.size());
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN) ||
        !CryptCATAdminCalcHashFromFileHandle2(admin, file, &size, hash.data(), 0) || size > hash.size())
        return {};
    cleanup.catalog = CryptCATAdminEnumCatalogFromHash(admin, hash.data(), size, 0, nullptr);
    if (!cleanup.catalog)
        return {};
    CATALOG_INFO info{};
    info.cbStruct = sizeof(info);
    if (!CryptCATCatalogInfoFromContext(cleanup.catalog, &info, 0))
        return {};
    constexpr std::wstring_view hex = L"0123456789ABCDEF";
    std::wstring tag;
    for (DWORD i = 0; i < size; ++i) {
        tag += hex[hash[i] >> 4];
        tag += hex[hash[i] & 15];
    }
    WINTRUST_CATALOG_INFO member{};
    member.cbStruct = sizeof(member);
    member.pcwszCatalogFilePath = info.wszCatalogFile;
    member.pcwszMemberTag = tag.c_str();
    member.pcwszMemberFilePath = path.c_str();
    member.hMemberFile = file;
    member.hCatAdmin = admin;
    member.pbCalculatedFileHash = hash.data();
    member.cbCalculatedFileHash = size;
    WINTRUST_DATA data{};
    data.dwUnionChoice = WTD_CHOICE_CATALOG;
    data.pCatalog = &member;
    return verify(data);
}

void append_registry(std::wstring& report, HKEY root, const wchar_t* key, REGSAM view,
                     const wchar_t* label) {
    HKEY handle = nullptr;
    if (RegOpenKeyExW(root, key, 0, KEY_QUERY_VALUE | view, &handle) != ERROR_SUCCESS)
        return;
    struct CloseKey {
        HKEY handle;
        ~CloseKey() { RegCloseKey(handle); }
    } cleanup{handle};
    std::vector<std::wstring> values;
    std::array<wchar_t, 16384> name{}, data{};
    for (DWORD index = 0; index < 512; ++index) {
        DWORD length = static_cast<DWORD>(name.size());
        DWORD size = static_cast<DWORD>((data.size() - 1) * sizeof(wchar_t));
        DWORD type = 0;
        const auto status = RegEnumValueW(handle, index, name.data(), &length, nullptr, &type,
                                          reinterpret_cast<BYTE*>(data.data()), &size);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ))
            continue;
        data[size / sizeof(wchar_t)] = L'\0';
        values.push_back(std::wstring(name.data(), length) + L"\r\n" + data.data());
    }
    if (values.empty())
        return;
    std::sort(values.begin(), values.end());
    report += std::wstring(L"\r\n") + label + L"\r\n";
    for (const auto& value : values)
        report += value + L"\r\n\r\n";
}

void append_folder(std::wstring& report, REFKNOWNFOLDERID id, const wchar_t* label) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw)))
        return;
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> folder(raw, CoTaskMemFree);
    const auto pattern = std::wstring(folder.get()) + L"\\*";
    WIN32_FIND_DATAW entry{};
    const HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE)
        return;
    struct CloseFind { HANDLE handle; ~CloseFind() { FindClose(handle); } } cleanup{search};
    std::vector<std::wstring> names;
    do {
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            CompareStringOrdinal(entry.cFileName, -1, L"desktop.ini", -1, TRUE) != CSTR_EQUAL)
            names.emplace_back(entry.cFileName);
    } while (names.size() < 512 && FindNextFileW(search, &entry));
    if (names.empty())
        return;
    std::sort(names.begin(), names.end());
    report += std::wstring(L"\r\n") + label + L"\r\n" + folder.get() + L"\r\n\r\n";
    for (const auto& name : names)
        report += name + L"\r\n";
}

} // namespace

std::wstring publisher_report(const std::wstring& image_path) {
    if (image_path.empty())
        return qp::tr(L"The executable path is unavailable.");
    std::wstring report = qp::tr(L"EXECUTABLE\r\n") + image_path + L"\r\n\r\n";
    const HANDLE raw = CreateFileW(image_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return report + qp::tr(L"Windows could not open this executable for verification.");
    const std::unique_ptr<void, decltype(&CloseHandle)> file(raw, CloseHandle);
    WINTRUST_FILE_INFO image{};
    image.cbStruct = sizeof(image);
    image.pcwszFilePath = image_path.c_str();
    image.hFile = file.get();
    WINTRUST_DATA data{};
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &image;
    auto answer = verify(data);
    bool catalog = false;
    if (answer.status == TRUST_E_NOSIGNATURE) {
        for (const auto* algorithm : {L"SHA256", L"SHA1"}) {
            auto alternative = verify_catalog(file.get(), image_path, algorithm);
            if (alternative.status == TRUST_E_NOSIGNATURE)
                continue;
            answer = std::move(alternative);
            catalog = true;
            if (answer.status == ERROR_SUCCESS)
                break;
        }
    }
    if (answer.status == ERROR_SUCCESS) {
        report += qp::tr(L"Windows verified the signature using its local trust store.\r\n");
        if (!answer.signer.empty())
            report += qp::tr(L"Publisher    ") + answer.signer + L"\r\n";
        report += catalog ? qp::tr(L"Source    Installed signature catalog\r\n") : qp::tr(L"Source    Embedded signature\r\n");
    } else if (answer.status == TRUST_E_NOSIGNATURE) {
        report += qp::tr(L"Windows found no embedded signature or matching local catalog entry.\r\n");
    } else {
        wchar_t result[24]{};
        std::swprintf(result, 24, L"0x%08lX", static_cast<unsigned long>(answer.status));
        report += std::wstring(qp::tr(L"Windows did not establish signature trust.\r\nResult    ")) + result + L"\r\n";
    }
    return report + qp::tr(L"\r\nOffline signature check. A valid signature establishes publisher identity and file integrity.");
}

std::wstring startup_report() {
    std::wstring report = std::wstring(qp::tr(L"Startup folders and Run registry entries visible to this Windows account. ")) +
                          qp::tr(L"For enabled status and changes, use Windows Startup settings.\r\n");
    const auto intro_length = report.size();
    constexpr wchar_t run[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr wchar_t once[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce";
    append_registry(report, HKEY_CURRENT_USER, run, 0, qp::tr(L"THIS USER  \u00B7  RUN"));
    append_registry(report, HKEY_CURRENT_USER, once, 0, qp::tr(L"THIS USER  \u00B7  RUN ONCE"));
    append_registry(report, HKEY_LOCAL_MACHINE, run, KEY_WOW64_64KEY, qp::tr(L"ALL USERS  \u00B7  RUN"));
    append_registry(report, HKEY_LOCAL_MACHINE, once, KEY_WOW64_64KEY, qp::tr(L"ALL USERS  \u00B7  RUN ONCE"));
    append_registry(report, HKEY_LOCAL_MACHINE, run, KEY_WOW64_32KEY, qp::tr(L"ALL USERS  \u00B7  32-BIT RUN"));
    append_registry(report, HKEY_LOCAL_MACHINE, once, KEY_WOW64_32KEY, qp::tr(L"ALL USERS  \u00B7  32-BIT RUN ONCE"));
    append_folder(report, FOLDERID_Startup, qp::tr(L"THIS USER  \u00B7  STARTUP FOLDER"));
    append_folder(report, FOLDERID_CommonStartup, qp::tr(L"ALL USERS  \u00B7  STARTUP FOLDER"));
    if (report.size() == intro_length)
        report += qp::tr(L"\r\nNo entries were found in the accessible locations.");
    return report;
}

} // namespace qp
