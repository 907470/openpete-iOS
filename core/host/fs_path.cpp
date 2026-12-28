// core/host/fs_path.cpp - narrow strings to and from std::filesystem::path
// (contract in openpete_fs_path.h).
#include "openpete_fs_path.h"

#ifdef _WIN32
#include <windows.h>

namespace {

/** @brief Decode a string in one code page.
 *
 * @param text The string; not empty.
 * @param page The code page.
 * @param flags MultiByteToWideChar flags.
 * @return The text, empty when the bytes are invalid under the flags. */
std::wstring decode(const std::string& text, UINT page, DWORD flags) {
    const int len = (int)text.size();
    const int n = MultiByteToWideChar(page, flags, text.data(), len, nullptr, 0);
    std::wstring out(n > 0 ? (size_t)n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(page, flags, text.data(), len, out.data(), n);
    return out;
}

/** @brief Return the system's ANSI code page, which a manifest's activeCodePage does not change.
 *
 * @return The code page, or CP_ACP when the system names none. */
UINT system_ansi_page() {
    DWORD page = 0;
    const int n = GetLocaleInfoW(LOCALE_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                                 reinterpret_cast<LPWSTR>(&page), sizeof page / sizeof(WCHAR));
    return n > 0 && page ? page : CP_ACP;
}

}  // namespace

std::filesystem::path op_fs_path(const std::string& text) {
    if (text.empty()) return {};
    std::wstring w = decode(text, CP_ACP, MB_ERR_INVALID_CHARS);
    if (w.empty()) w = decode(text, system_ansi_page(), 0);
    return std::filesystem::path(std::move(w));
}

std::string op_fs_text(const std::filesystem::path& path) {
    const std::wstring& w = path.native();
    const int len = (int)w.size();
    const int n = len ? WideCharToMultiByte(CP_ACP, 0, w.data(), len, nullptr, 0, nullptr, nullptr) : 0;
    std::string out(n > 0 ? (size_t)n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_ACP, 0, w.data(), len, out.data(), n, nullptr, nullptr);
    return out;
}

#else

std::filesystem::path op_fs_path(const std::string& text) { return std::filesystem::path(text); }

std::string op_fs_text(const std::filesystem::path& path) { return path.native(); }

#endif
