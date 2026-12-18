// ==WindhawkMod==
// @id              icon-theme-folders
// @name            Icon Theme Folders
// @description     Replaces taskbar and Start menu app icons with PNGs from a light folder or a dark folder, following the Windows theme
// @version         0.2.0
// @author          Frixed
// @include         explorer.exe
// @include         StartMenuExperienceHost.exe
// @architecture    x86-64
// @compilerOptions -lole32 -loleaut32 -lruntimeobject -lshlwapi
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Icon Theme Folders

Swaps the icons of the **taskbar** and the **Start menu** for your own PNG files,
using one folder for the light theme and another for the dark theme. When Windows
changes theme, the icons change with it, a bit like the light/dark icons of
macOS Tahoe.

Everything is event driven, there are no timers and no polling:

* the theme is watched with a registry change notification,
* the icon folders and the aliases file are watched with file change
  notifications, so a PNG you copy in shows up right away,
* the taskbar is updated from the same hooks the taskbar itself runs on,
* the Start menu is updated when its layout changes or when it is opened.

## How it works

Set **Light icons folder** and **Dark icons folder** in the settings and put one
PNG per app in each of them. If an app has no PNG for the current theme, its
original icon is left alone, so you only need to make the apps you want.

## How to name the files

The mod writes every app it sees to the Windhawk log, together with the PNG it
matched, or `(no icon)`. Open the log, open the Start menu and hover the taskbar,
and you will see lines like:

    [taskbar] "gimp.GimpApplication" -> (no icon)
    [start] "Blender 5.3" -> C:\IconTheme\dark\Blender.png

Names are tried from most to least specific and the first file that exists wins.
Letter case does not matter.

**Taskbar** (identified by the app id the taskbar uses):
* the full id, with `\ / : * ? " < > |` replaced by `_`
* classic apps (`{GUID}\...\app.exe`): `app.exe.png` and `app.png`
* Store apps (`Package_hash!App`): `Package_hash.png`, `Package.png`, the last
  part of the package name, and the part after the `!`
* other ids with dots (`gimp.GimpApplication`): the full id, and the last part
  (`GimpApplication.png`)

**Start menu** (identified by the name shown under the icon):
* the name as displayed, for example `Visual Studio Code.png`
* optionally the same name without a trailing version number, so
  `Blender 5.3` also matches `Blender.png` (see "Ignore version numbers")

A file called `Affinity.png` therefore works for both the taskbar and the Start
menu when the executable and the displayed name agree.

## Aliases

For apps with awkward names (for example an id that is just a hash), create a
text file at the path set in **Aliases file** with one `name = file` per line:

    ; a comment
    F0DC299D809B9700 = Zen
    immersivecontrolpanel = Settings

The left side is any of the names from the log. The right side is the PNG to use
(with or without `.png`). The alias is tried first, then the normal names.
Aliases work for both the taskbar and the Start menu, and the file is reloaded
as soon as you save it. UTF-8 and UTF-16 are supported.

## Notes

* PNGs with transparency, square, 256 px or more are recommended.
* The taskbar and Start menu follow the **Windows mode** (System) by default. Use
  the "Theme to follow" setting to follow the **App mode** instead, or force a
  theme to test.
* The icon folders must exist when the mod starts, otherwise they cannot be
  watched. Create them and then toggle any setting, or restart the mod.
* This mod relies on internal names of the Windows 11 taskbar and Start menu
  (the same ones used by other Windhawk mods). A Windows update can change them,
  and then the icons simply stop being replaced.
* The first time, and after some Windows updates, Windhawk downloads the symbols
  for the taskbar. The icons change once that finishes.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- lightFolder: "%USERPROFILE%\\IconTheme\\light"
  $name: Light icons folder
  $description: Folder with the PNG icons used when Windows is in light mode. Environment variables are allowed.
- darkFolder: "%USERPROFILE%\\IconTheme\\dark"
  $name: Dark icons folder
  $description: Folder with the PNG icons used when Windows is in dark mode. Environment variables are allowed.
- aliasesFile: "%USERPROFILE%\\IconTheme\\aliases.ini"
  $name: Aliases file
  $description: Optional text file with one "name = file" per line, for apps whose names are awkward. Used for both themes.
- stripVersion: true
  $name: Ignore version numbers in Start menu names
  $description: When on, "Blender 5.3" also matches Blender.png. Turn it off if a game and its sequel must have different icons (for example Counter-Strike and Counter-Strike 2).
- themeSource: system
  $name: Theme to follow
  $options:
  - system: Windows mode (taskbar and Start color mode)
  - apps: App mode
- forceTheme: auto
  $name: Force a theme (for testing)
  $options:
  - auto: Follow Windows
  - light: Always use the light folder
  - dark: Always use the dark folder
- applyTaskbar: true
  $name: Replace taskbar icons
- applyStartMenu: true
  $name: Replace Start menu icons
- decodeSize: 64
  $name: Icon decode size (logical pixels)
  $description: PNGs are decoded at this width to save memory. 64 is enough for most displays, use 96 or 128 for very high DPI. 0 keeps the full size.
- logNames: true
  $name: Log the apps found
  $description: Writes each app name and the PNG it matched to the Windhawk log, to help you name your files.
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>
#undef GetCurrentTime

#include <shlwapi.h>

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/base.h>

namespace wf = winrt::Windows::Foundation;
namespace wcore = winrt::Windows::UI::Core;
namespace wux = winrt::Windows::UI::Xaml;
namespace wuxa = winrt::Windows::UI::Xaml::Automation;
namespace wuc = winrt::Windows::UI::Xaml::Controls;
namespace wuxm = winrt::Windows::UI::Xaml::Media;
namespace wuxmi = winrt::Windows::UI::Xaml::Media::Imaging;

// ===========================================================================
// Name matching (plain C++, no Windows or XAML dependencies)
// ===========================================================================
// BEGIN PURE
namespace iconname {

inline std::wstring Lower(std::wstring s) {
    for (auto& c : s) {
        c = (wchar_t)std::towlower(c);
    }
    return s;
}

inline bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
    return s.size() >= suffix.size() &&
           Lower(s.substr(s.size() - suffix.size())) == Lower(suffix);
}

inline std::wstring Trim(const std::wstring& s) {
    size_t begin = s.find_first_not_of(L" \t\r\n");
    if (begin == std::wstring::npos) {
        return L"";
    }
    size_t end = s.find_last_not_of(L" \t\r\n");
    return s.substr(begin, end - begin + 1);
}

// Makes a string safe to use as a file name (without extension).
inline std::wstring Sanitize(std::wstring s) {
    for (auto& c : s) {
        if (c < 32 || std::wcschr(L"\\/:*?\"<>|", c)) {
            c = L'_';
        }
    }
    size_t begin = s.find_first_not_of(L" .");
    if (begin == std::wstring::npos) {
        return L"";
    }
    size_t end = s.find_last_not_of(L" .");
    return s.substr(begin, end - begin + 1);
}

inline void AddUnique(std::vector<std::wstring>& out, const std::wstring& raw) {
    std::wstring s = Sanitize(raw);
    if (s.empty()) {
        return;
    }
    std::wstring lower = Lower(s);
    for (const auto& existing : out) {
        if (Lower(existing) == lower) {
            return;
        }
    }
    out.push_back(std::move(s));
}

// "Appid: Foo!App" -> "Foo!App"
inline std::wstring StripAppidPrefix(const std::wstring& id) {
    const std::wstring prefix = L"Appid:";
    if (id.size() >= prefix.size() &&
        Lower(id.substr(0, prefix.size())) == Lower(prefix)) {
        std::wstring rest = id.substr(prefix.size());
        size_t start = rest.find_first_not_of(L' ');
        return start == std::wstring::npos ? L"" : rest.substr(start);
    }
    return id;
}

// File names (without ".png"), most specific first, for a taskbar app id.
inline std::vector<std::wstring> TaskbarCandidates(const std::wstring& key) {
    std::vector<std::wstring> out;
    AddUnique(out, key);

    size_t slash = key.find_last_of(L'\\');
    if (slash != std::wstring::npos) {
        std::wstring base = key.substr(slash + 1);
        AddUnique(out, base);
        if (EndsWithNoCase(base, L".exe")) {
            AddUnique(out, base.substr(0, base.size() - 4));
        }
    }

    size_t bang = key.find(L'!');
    if (bang != std::wstring::npos) {
        std::wstring family = key.substr(0, bang);
        AddUnique(out, family);

        size_t underscore = family.find(L'_');
        std::wstring package =
            underscore == std::wstring::npos ? family : family.substr(0, underscore);
        AddUnique(out, package);

        size_t dot = package.find_last_of(L'.');
        if (dot != std::wstring::npos) {
            AddUnique(out, package.substr(dot + 1));
        }

        std::wstring appPart = key.substr(bang + 1);
        if (!appPart.empty() && Lower(appPart) != L"app") {
            AddUnique(out, appPart);
        }
    } else if (EndsWithNoCase(key, L".exe")) {
        AddUnique(out, key.substr(0, key.size() - 4));
    } else if (slash == std::wstring::npos) {
        // Ids like "gimp.GimpApplication": also accept the last part.
        size_t dot = key.find_last_of(L'.');
        if (dot != std::wstring::npos && dot + 1 < key.size()) {
            AddUnique(out, key.substr(dot + 1));
        }
    }

    return out;
}

// "Blender 5.3" -> "Blender", "Left 4 Dead 2" -> "Left 4 Dead".
inline std::wstring StripVersionSuffix(std::wstring name) {
    for (;;) {
        size_t space = name.find_last_of(L' ');
        if (space == std::wstring::npos || space == 0) {
            break;
        }
        std::wstring token = name.substr(space + 1);
        bool hasDigit = false;
        bool onlyVersionChars = !token.empty();
        for (wchar_t c : token) {
            if (c >= L'0' && c <= L'9') {
                hasDigit = true;
            } else if (c != L'.') {
                onlyVersionChars = false;
                break;
            }
        }
        if (!onlyVersionChars || !hasDigit) {
            break;
        }
        name = name.substr(0, space);
    }
    return name;
}

// File names (without ".png") for a name shown in the Start menu.
inline std::vector<std::wstring> DisplayNameCandidates(const std::wstring& name,
                                                       bool stripVersion) {
    std::vector<std::wstring> out;
    AddUnique(out, name);
    if (stripVersion) {
        AddUnique(out, StripVersionSuffix(name));
    }
    return out;
}

// One "key = target" line of the aliases file. The key is stored sanitized and
// lower case so it can be compared with the candidate names.
struct Alias {
    std::wstring key;
    std::wstring target;
};

inline std::vector<Alias> ParseAliases(const std::wstring& text) {
    std::vector<Alias> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) {
            end = text.size();
        }
        std::wstring line = Trim(text.substr(pos, end - pos));
        pos = end + 1;

        if (line.empty() || line[0] == L';' || line[0] == L'#') {
            continue;
        }
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) {
            continue;
        }

        std::wstring key = Trim(line.substr(0, eq));
        std::wstring target = Trim(line.substr(eq + 1));
        if (EndsWithNoCase(target, L".png")) {
            target = target.substr(0, target.size() - 4);
        }
        if (key.empty() || target.empty()) {
            continue;
        }

        out.push_back({Lower(Sanitize(key)), target});
    }
    return out;
}

// Puts the alias targets whose key matches any candidate in front of them.
inline std::vector<std::wstring> ApplyAliases(
    const std::vector<std::wstring>& base,
    const std::vector<Alias>& aliases) {
    std::vector<std::wstring> out;
    for (const auto& alias : aliases) {
        for (const auto& candidate : base) {
            if (Lower(candidate) == alias.key) {
                AddUnique(out, alias.target);
                break;
            }
        }
    }
    for (const auto& candidate : base) {
        AddUnique(out, candidate);
    }
    return out;
}

}  // namespace iconname
// END PURE

// ===========================================================================
// Settings and theme
// ===========================================================================

struct Settings {
    std::wstring lightFolder;
    std::wstring darkFolder;
    std::wstring aliasesFile;
    bool stripVersion = true;
    bool useSystemTheme = true;
    int forceTheme = 0;  // 0 = auto, 1 = light, 2 = dark
    bool applyTaskbar = true;
    bool applyStartMenu = true;
    int decodeSize = 64;
    bool logNames = true;
};

std::mutex g_settingsMutex;
Settings g_settings;

Settings GetSettings() {
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    return g_settings;
}

std::wstring ExpandFolder(PCWSTR raw) {
    if (!raw || !*raw) {
        return L"";
    }
    DWORD size = ExpandEnvironmentStringsW(raw, nullptr, 0);
    if (size == 0) {
        return raw;
    }
    std::wstring expanded(size, L'\0');
    DWORD written = ExpandEnvironmentStringsW(raw, expanded.data(), size);
    if (written == 0) {
        return raw;
    }
    expanded.resize(written - 1);
    while (!expanded.empty() &&
           (expanded.back() == L'\\' || expanded.back() == L'/')) {
        expanded.pop_back();
    }
    return expanded;
}

// Cache of "does this file exist" lookups. Cleared when the watched folders
// change; the lifetime is only a safety net if a folder cannot be watched.
struct FileCacheEntry {
    ULONGLONG tick;
    std::wstring path;  // empty = not found
};
std::mutex g_fileCacheMutex;
std::unordered_map<std::wstring, FileCacheEntry> g_fileCache;

void ClearFileCache() {
    std::lock_guard<std::mutex> lock(g_fileCacheMutex);
    g_fileCache.clear();
}

// ---- aliases file ---------------------------------------------------------

std::wstring ReadTextFile(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return L"";
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        size.QuadPart > (1 << 20)) {
        CloseHandle(file);
        return L"";
    }

    std::string bytes((size_t)size.QuadPart, '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(file, bytes.data(), (DWORD)bytes.size(), &read, nullptr);
    CloseHandle(file);
    if (!ok) {
        return L"";
    }
    bytes.resize(read);

    if (bytes.size() >= 2 && (unsigned char)bytes[0] == 0xFF &&
        (unsigned char)bytes[1] == 0xFE) {
        return std::wstring((const wchar_t*)(bytes.data() + 2),
                            (bytes.size() - 2) / sizeof(wchar_t));
    }

    size_t skip = (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF &&
                   (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF)
                      ? 3
                      : 0;
    int length = MultiByteToWideChar(CP_UTF8, 0, bytes.data() + skip,
                                     (int)(bytes.size() - skip), nullptr, 0);
    if (length <= 0) {
        return L"";
    }
    std::wstring out(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data() + skip, (int)(bytes.size() - skip),
                        out.data(), length);
    return out;
}

std::mutex g_aliasMutex;
std::vector<iconname::Alias> g_aliases;

void LoadAliases(const std::wstring& path) {
    std::vector<iconname::Alias> parsed;
    if (!path.empty()) {
        parsed = iconname::ParseAliases(ReadTextFile(path));
    }

    size_t count = parsed.size();
    {
        std::lock_guard<std::mutex> lock(g_aliasMutex);
        g_aliases = std::move(parsed);
    }
    Wh_Log(L"Aliases loaded: %d", (int)count);
}

std::vector<std::wstring> ExpandWithAliases(const std::vector<std::wstring>& base) {
    std::lock_guard<std::mutex> lock(g_aliasMutex);
    return g_aliases.empty() ? base : iconname::ApplyAliases(base, g_aliases);
}

void LoadSettings() {
    Settings s;

    {
        auto value = WindhawkUtils::StringSetting::make(L"lightFolder");
        s.lightFolder = ExpandFolder(value.get());
    }
    {
        auto value = WindhawkUtils::StringSetting::make(L"darkFolder");
        s.darkFolder = ExpandFolder(value.get());
    }
    {
        auto value = WindhawkUtils::StringSetting::make(L"aliasesFile");
        s.aliasesFile = ExpandFolder(value.get());
    }
    {
        auto value = WindhawkUtils::StringSetting::make(L"themeSource");
        s.useSystemTheme = !(value.get() && wcscmp(value.get(), L"apps") == 0);
    }
    {
        auto value = WindhawkUtils::StringSetting::make(L"forceTheme");
        PCWSTR v = value.get();
        s.forceTheme = (v && wcscmp(v, L"light") == 0)  ? 1
                       : (v && wcscmp(v, L"dark") == 0) ? 2
                                                        : 0;
    }
    s.stripVersion = Wh_GetIntSetting(L"stripVersion") != 0;
    s.applyTaskbar = Wh_GetIntSetting(L"applyTaskbar") != 0;
    s.applyStartMenu = Wh_GetIntSetting(L"applyStartMenu") != 0;
    s.decodeSize = std::clamp<int>(Wh_GetIntSetting(L"decodeSize"), 0, 1024);
    s.logNames = Wh_GetIntSetting(L"logNames") != 0;

    std::wstring aliasesFile = s.aliasesFile;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        g_settings = std::move(s);
    }
    ClearFileCache();
    LoadAliases(aliasesFile);
}

constexpr WCHAR kPersonalizeKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

bool IsLightTheme(const Settings& s) {
    if (s.forceTheme == 1) {
        return true;
    }
    if (s.forceTheme == 2) {
        return false;
    }

    DWORD value = 1;
    DWORD size = sizeof(value);
    LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER, kPersonalizeKey,
        s.useSystemTheme ? L"SystemUsesLightTheme" : L"AppsUseLightTheme",
        RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (status != ERROR_SUCCESS) {
        return true;
    }
    return value != 0;
}

// ===========================================================================
// Finding the PNG for an app
// ===========================================================================

// Looks for "<folder>\<candidate>.png" for each candidate, in order.
std::wstring FindIconFile(const std::wstring& folder,
                          const std::vector<std::wstring>& candidates) {
    if (folder.empty()) {
        return L"";
    }

    constexpr ULONGLONG kCacheLifetimeMs = 10000;
    ULONGLONG now = GetTickCount64();

    for (const auto& candidate : candidates) {
        std::wstring cacheKey = folder + L"|" + candidate;

        {
            std::lock_guard<std::mutex> lock(g_fileCacheMutex);
            auto it = g_fileCache.find(cacheKey);
            if (it != g_fileCache.end() &&
                now - it->second.tick < kCacheLifetimeMs) {
                if (!it->second.path.empty()) {
                    return it->second.path;
                }
                continue;
            }
        }

        std::wstring path = folder + L"\\" + candidate + L".png";
        DWORD attributes = GetFileAttributesW(path.c_str());
        bool exists = attributes != INVALID_FILE_ATTRIBUTES &&
                      !(attributes & FILE_ATTRIBUTE_DIRECTORY);

        {
            std::lock_guard<std::mutex> lock(g_fileCacheMutex);
            g_fileCache[cacheKey] = {now, exists ? path : std::wstring()};
        }

        if (exists) {
            return path;
        }
    }

    return L"";
}

std::mutex g_loggedMutex;
std::unordered_set<std::wstring> g_logged;

void LogMatch(const Settings& s,
              PCWSTR kind,
              const std::wstring& name,
              const std::wstring& path) {
    if (!s.logNames) {
        return;
    }

    std::wstring key = std::wstring(kind) + L"|" + name + L"|" + path;
    {
        std::lock_guard<std::mutex> lock(g_loggedMutex);
        if (!g_logged.insert(key).second) {
            return;
        }
    }

    if (path.empty()) {
        Wh_Log(L"[%s] \"%s\" -> (no icon)", kind, name.c_str());
    } else {
        Wh_Log(L"[%s] \"%s\" -> %s", kind, name.c_str(), path.c_str());
    }
}

// ===========================================================================
// Loading PNGs and putting them on Image controls
// ===========================================================================

wf::Uri FileUri(const std::wstring& path) {
    std::wstring uri(path.size() * 3 + 16, L'\0');
    DWORD length = (DWORD)uri.size();
    HRESULT hr = UrlCreateFromPathW(path.c_str(), uri.data(), &length, 0);
    if (FAILED(hr)) {
        Wh_Log(L"UrlCreateFromPath returned 0x%08X", hr);
        return nullptr;
    }
    uri.resize(length);
    return wf::Uri(uri);
}

struct CachedBitmap {
    wuxmi::BitmapImage bitmap{nullptr};
    ULONGLONG lastWrite = 0;
    int decodeSize = 0;
};

// XAML objects belong to the thread that created them, so the cache is
// per-thread. Never destroyed: the DLL can be unloaded before the thread ends.
[[clang::no_destroy]] thread_local std::unordered_map<std::wstring, CachedBitmap>
    t_bitmaps;

wuxmi::BitmapImage GetBitmap(const std::wstring& path, int decodeSize) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        return nullptr;
    }
    ULONGLONG lastWrite = ((ULONGLONG)data.ftLastWriteTime.dwHighDateTime << 32) |
                          data.ftLastWriteTime.dwLowDateTime;

    auto it = t_bitmaps.find(path);
    if (it != t_bitmaps.end() && it->second.lastWrite == lastWrite &&
        it->second.decodeSize == decodeSize && it->second.bitmap) {
        return it->second.bitmap;
    }

    auto uri = FileUri(path);
    if (!uri) {
        return nullptr;
    }

    wuxmi::BitmapImage bitmap;
    bitmap.DecodePixelType(wuxmi::DecodePixelType::Logical);
    if (decodeSize > 0) {
        bitmap.DecodePixelWidth(decodeSize);
    }
    bitmap.UriSource(uri);

    t_bitmaps[path] = {bitmap, lastWrite, decodeSize};
    return bitmap;
}

// Identity of a COM object, regardless of which interface it is seen through.
void* Identity(wf::IInspectable const& object) {
    try {
        if (!object) {
            return nullptr;
        }
        auto unknown = object.try_as<wf::IUnknown>();
        return unknown ? winrt::get_abi(unknown) : nullptr;
    } catch (...) {
        return nullptr;
    }
}

enum class Kind { Taskbar, Start };

struct Applied {
    winrt::weak_ref<wuc::Image> image;
    winrt::weak_ref<wux::FrameworkElement> owner;
    wuxm::ImageSource original{nullptr};
    wuxm::ImageSource applied{nullptr};
    Kind kind = Kind::Taskbar;
};

std::mutex g_appliedMutex;
std::unordered_map<void*, Applied> g_applied;

// Puts the PNG at `path` on the image, or puts the original icon back when
// `path` is empty.
void SetImagePath(wuc::Image const& image,
                  wux::FrameworkElement const& owner,
                  Kind kind,
                  const std::wstring& path,
                  int decodeSize) {
    void* key = winrt::get_abi(image);
    wuxm::ImageSource current = image.Source();

    std::lock_guard<std::mutex> lock(g_appliedMutex);
    auto it = g_applied.find(key);

    if (path.empty()) {
        if (it != g_applied.end()) {
            if (Identity(current) && Identity(current) == Identity(it->second.applied)) {
                image.Source(it->second.original);
            }
            g_applied.erase(it);
        }
        return;
    }

    wuxmi::BitmapImage bitmap = GetBitmap(path, decodeSize);
    if (!bitmap) {
        return;
    }

    if (it == g_applied.end()) {
        Applied entry;
        entry.image = winrt::make_weak(image);
        entry.owner = winrt::make_weak(owner);
        entry.original = current;
        entry.kind = kind;
        it = g_applied.emplace(key, std::move(entry)).first;
    } else if (Identity(current) != Identity(it->second.applied)) {
        // The app put a new icon on the control: that one is now the original.
        it->second.original = current;
        it->second.owner = winrt::make_weak(owner);
    }

    if (Identity(current) != Identity(bitmap)) {
        image.Source(bitmap);
    }
    it->second.applied = bitmap;
}

template <typename F>
void RunOnObjectThread(wux::DependencyObject const& object, F fn, bool wait) {
    try {
        auto dispatcher = object.Dispatcher();
        if (!dispatcher) {
            return;
        }
        if (dispatcher.HasThreadAccess()) {
            fn();
            return;
        }
        auto operation =
            dispatcher.RunAsync(wcore::CoreDispatcherPriority::Normal,
                                [fn]() mutable { fn(); });
        if (wait) {
            operation.get();
        }
    } catch (...) {
    }
}

void PruneApplied() {
    std::lock_guard<std::mutex> lock(g_appliedMutex);
    for (auto it = g_applied.begin(); it != g_applied.end();) {
        if (!it->second.image.get()) {
            it = g_applied.erase(it);
        } else {
            ++it;
        }
    }
}

void RestoreAll() {
    std::vector<Applied> entries;
    {
        std::lock_guard<std::mutex> lock(g_appliedMutex);
        for (auto& pair : g_applied) {
            entries.push_back(pair.second);
        }
        g_applied.clear();
    }

    for (auto& entry : entries) {
        auto image = entry.image.get();
        if (!image) {
            continue;
        }
        RunOnObjectThread(
            image,
            [image, original = entry.original, applied = entry.applied]() {
                try {
                    auto current = image.Source();
                    if (Identity(current) && Identity(current) == Identity(applied)) {
                        image.Source(original);
                    }
                } catch (...) {
                }
            },
            true);
    }
}

wuc::Image FindImageByName(wux::DependencyObject const& root,
                           std::wstring_view name,
                           int depth = 0) {
    if (depth > 10) {
        return nullptr;
    }
    int count = wuxm::VisualTreeHelper::GetChildrenCount(root);
    for (int i = 0; i < count; i++) {
        auto child = wuxm::VisualTreeHelper::GetChild(root, i);
        if (!child) {
            continue;
        }
        if (auto image = child.try_as<wuc::Image>()) {
            if (std::wstring_view(image.Name()) == name) {
                return image;
            }
        }
        if (auto found = FindImageByName(child, name, depth + 1)) {
            return found;
        }
    }
    return nullptr;
}

// ===========================================================================
// Taskbar (explorer.exe)
// ===========================================================================

std::atomic<bool> g_unloading{false};
std::atomic<bool> g_taskbarViewDllLoaded{false};

struct TrackedButton {
    winrt::weak_ref<wux::FrameworkElement> ref;
    wcore::CoreDispatcher dispatcher{nullptr};
};

std::mutex g_taskbarMutex;
[[clang::no_destroy]] wcore::CoreDispatcher g_taskbarDispatcher{nullptr};
std::unordered_map<void*, TrackedButton> g_trackedButtons;
std::unordered_set<void*> g_pendingButtons;
std::atomic<unsigned> g_taskbarCalls{0};

void ApplyTaskbarButton(wux::FrameworkElement const& button) {
    Settings s = GetSettings();

    std::wstring id = std::wstring(
        wuxa::AutomationProperties::GetAutomationId(button).c_str());
    if (id.empty()) {
        return;
    }

    auto image = FindImageByName(button, L"Icon");
    if (!image) {
        return;
    }

    std::wstring key = iconname::StripAppidPrefix(id);
    std::wstring path;
    if (s.applyTaskbar) {
        bool light = IsLightTheme(s);
        path = FindIconFile(
            light ? s.lightFolder : s.darkFolder,
            ExpandWithAliases(iconname::TaskbarCandidates(key)));
        LogMatch(s, L"taskbar", key, path);
    }

    SetImagePath(image, button, Kind::Taskbar, path, s.decodeSize);
}

// Re-applies every button the taskbar has shown us, on each button's own
// thread. Called when the theme, the icon folders or the settings change.
void RefreshTaskbar() {
    std::vector<std::pair<void*, TrackedButton>> buttons;
    {
        std::lock_guard<std::mutex> lock(g_taskbarMutex);
        for (auto& entry : g_trackedButtons) {
            buttons.emplace_back(entry.first, entry.second);
        }
    }

    for (auto& entry : buttons) {
        if (!entry.second.dispatcher) {
            continue;
        }
        void* key = entry.first;
        try {
            entry.second.dispatcher.RunAsync(
                wcore::CoreDispatcherPriority::Normal,
                [weak = entry.second.ref, key]() {
                    if (g_unloading) {
                        return;
                    }
                    auto element = weak.get();
                    if (!element) {
                        std::lock_guard<std::mutex> lock(g_taskbarMutex);
                        g_trackedButtons.erase(key);
                        return;
                    }
                    try {
                        ApplyTaskbarButton(element);
                    } catch (...) {
                    }
                });
        } catch (...) {
        }
    }
}

wux::FrameworkElement GetFrameworkElementFromNative(void* pThis) {
    try {
        void* iUnknownPtr = (void**)pThis + 3;
        wf::IUnknown iUnknown;
        winrt::copy_from_abi(iUnknown, iUnknownPtr);
        return iUnknown.try_as<wux::FrameworkElement>();
    } catch (...) {
        return nullptr;
    }
}

void ScheduleTaskbarButton(void* pThis) {
    if (g_unloading) {
        return;
    }

    try {
        auto element = GetFrameworkElementFromNative(pThis);
        if (!element) {
            return;
        }
        auto dispatcher = element.Dispatcher();
        if (!dispatcher) {
            return;
        }

        void* key = winrt::get_abi(element);
        {
            std::lock_guard<std::mutex> lock(g_taskbarMutex);
            if (!g_taskbarDispatcher) {
                g_taskbarDispatcher = dispatcher;
            }
            g_trackedButtons[key] = TrackedButton{winrt::make_weak(element), dispatcher};
            if (!g_pendingButtons.insert(key).second) {
                return;
            }
        }

        auto weak = winrt::make_weak(element);
        dispatcher.RunAsync(
            wcore::CoreDispatcherPriority::Low, [weak, key]() {
                {
                    std::lock_guard<std::mutex> lock(g_taskbarMutex);
                    g_pendingButtons.erase(key);
                }
                if (g_unloading) {
                    return;
                }
                auto element = weak.get();
                if (!element) {
                    return;
                }
                try {
                    ApplyTaskbarButton(element);
                } catch (...) {
                    Wh_Log(L"ApplyTaskbarButton error: %08X", winrt::to_hresult());
                }
                if ((++g_taskbarCalls % 256) == 0) {
                    PruneApplied();
                }
            });
    } catch (...) {
    }
}

using TaskListButton_UpdateVisualStates_t = void(WINAPI*)(void*);
TaskListButton_UpdateVisualStates_t TaskListButton_UpdateVisualStates_Original;
void WINAPI TaskListButton_UpdateVisualStates_Hook(void* pThis) {
    TaskListButton_UpdateVisualStates_Original(pThis);
    ScheduleTaskbarButton(pThis);
}

using TaskListButton_UpdateButtonPadding_t = void(WINAPI*)(void*);
TaskListButton_UpdateButtonPadding_t TaskListButton_UpdateButtonPadding_Original;
void WINAPI TaskListButton_UpdateButtonPadding_Hook(void* pThis) {
    TaskListButton_UpdateButtonPadding_Original(pThis);
    ScheduleTaskbarButton(pThis);
}

bool HookTaskbarViewDllSymbols(HMODULE module) {
    // Taskbar.View.dll, ExplorerExtensions.dll
    WindhawkUtils::SYMBOL_HOOK taskbarViewHooks[] = {
        {
            {LR"(private: void __cdecl winrt::Taskbar::implementation::TaskListButton::UpdateVisualStates(void))"},
            &TaskListButton_UpdateVisualStates_Original,
            TaskListButton_UpdateVisualStates_Hook,
        },
        {
            {LR"(private: void __cdecl winrt::Taskbar::implementation::TaskListButton::UpdateButtonPadding(void))"},
            &TaskListButton_UpdateButtonPadding_Original,
            TaskListButton_UpdateButtonPadding_Hook,
        },
    };

    if (!HookSymbols(module, taskbarViewHooks, ARRAYSIZE(taskbarViewHooks))) {
        Wh_Log(L"Failed to hook Taskbar.View.dll symbols");
        return false;
    }
    return true;
}

HMODULE GetTaskbarViewModuleHandle() {
    HMODULE module = GetModuleHandle(L"Taskbar.View.dll");
    return module ? module : GetModuleHandle(L"ExplorerExtensions.dll");
}

using LoadLibraryExW_t = decltype(&LoadLibraryExW);
LoadLibraryExW_t LoadLibraryExW_Original;
HMODULE WINAPI LoadLibraryExW_Hook(LPCWSTR lpLibFileName,
                                   HANDLE hFile,
                                   DWORD dwFlags) {
    HMODULE module = LoadLibraryExW_Original(lpLibFileName, hFile, dwFlags);
    if (module && !g_taskbarViewDllLoaded &&
        GetTaskbarViewModuleHandle() == module &&
        !g_taskbarViewDllLoaded.exchange(true)) {
        Wh_Log(L"Taskbar view module loaded: %s", lpLibFileName);
        if (HookTaskbarViewDllSymbols(module)) {
            Wh_ApplyHookOperations();
        }
    }
    return module;
}

void UninitTaskbar() {
    std::vector<wcore::CoreDispatcher> dispatchers;
    {
        std::lock_guard<std::mutex> lock(g_taskbarMutex);
        for (auto& entry : g_trackedButtons) {
            if (entry.second.dispatcher) {
                dispatchers.push_back(entry.second.dispatcher);
            }
        }
        if (g_taskbarDispatcher) {
            dispatchers.push_back(g_taskbarDispatcher);
        }
        g_taskbarDispatcher = nullptr;
        g_trackedButtons.clear();
        g_pendingButtons.clear();
    }

    // Each of these runs after every job queued on that thread before the
    // hooks were removed, so no job of this mod runs after it is unloaded.
    for (auto& dispatcher : dispatchers) {
        try {
            dispatcher.RunAsync(wcore::CoreDispatcherPriority::Low, [] {}).get();
        } catch (...) {
        }
    }

    RestoreAll();
}

// ===========================================================================
// Start menu (StartMenuExperienceHost.exe)
// ===========================================================================

std::atomic<bool> g_startInstalled{false};
std::atomic<bool> g_startScanPending{false};
std::atomic<bool> g_startForceRescan{false};

std::mutex g_startMutex;
[[clang::no_destroy]] wcore::CoreDispatcher g_startDispatcher{nullptr};
[[clang::no_destroy]] wux::Window g_startWindow{nullptr};
[[clang::no_destroy]] wux::FrameworkElement g_startLayoutRoot{nullptr};
winrt::event_token g_visibilityToken{};
winrt::event_token g_layoutToken{};

wcore::CoreDispatcher CopyStartDispatcher() {
    std::lock_guard<std::mutex> lock(g_startMutex);
    return g_startDispatcher;
}

// The element that holds an app's icon and name: a pinned tile, or the root
// grid of an item in the "All apps" list.
wux::FrameworkElement GetStartOwner(wuc::Image const& image) {
    wux::DependencyObject current = image;
    for (int i = 0; i < 10; i++) {
        current = wuxm::VisualTreeHelper::GetParent(current);
        if (!current) {
            break;
        }
        auto element = current.try_as<wux::FrameworkElement>();
        if (!element) {
            continue;
        }
        if (winrt::get_class_name(element) == L"StartMenu.PinnedListTile" ||
            element.Name() == L"RootGrid") {
            return element;
        }
    }
    return nullptr;
}

void FindDisplayText(wux::DependencyObject const& root,
                     std::wstring& named,
                     std::wstring& first,
                     int depth = 0) {
    if (depth > 8 || !named.empty()) {
        return;
    }
    int count = wuxm::VisualTreeHelper::GetChildrenCount(root);
    for (int i = 0; i < count; i++) {
        auto child = wuxm::VisualTreeHelper::GetChild(root, i);
        if (!child) {
            continue;
        }
        if (auto text = child.try_as<wuc::TextBlock>()) {
            std::wstring value = std::wstring(text.Text().c_str());
            if (!value.empty()) {
                if (std::wstring_view(text.Name()) == L"DisplayName") {
                    named = value;
                    return;
                }
                if (first.empty()) {
                    first = value;
                }
            }
        }
        FindDisplayText(child, named, first, depth + 1);
        if (!named.empty()) {
            return;
        }
    }
}

void ProcessStartImage(wuc::Image const& image, const Settings& s, bool light) {
    auto owner = GetStartOwner(image);
    if (!owner) {
        return;
    }

    std::wstring path;
    if (s.applyStartMenu) {
        std::wstring named, first;
        FindDisplayText(owner, named, first);
        std::wstring name = !named.empty() ? named : first;
        if (name.empty()) {
            return;
        }
        path = FindIconFile(
            light ? s.lightFolder : s.darkFolder,
            ExpandWithAliases(iconname::DisplayNameCandidates(name, s.stripVersion)));
        LogMatch(s, L"start", name, path);
    }

    SetImagePath(image, owner, Kind::Start, path, s.decodeSize);
}

void CollectStartImages(wux::DependencyObject const& root,
                        std::vector<wuc::Image>& out) {
    std::vector<wux::DependencyObject> stack;
    stack.push_back(root);
    while (!stack.empty()) {
        auto node = stack.back();
        stack.pop_back();

        int count = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < count; i++) {
            auto child = wuxm::VisualTreeHelper::GetChild(node, i);
            if (!child) {
                continue;
            }
            if (auto image = child.try_as<wuc::Image>()) {
                std::wstring_view name(image.Name());
                if (name == L"Logo" || name == L"AllAppsItemLogo" ||
                    name == L"AllAppsTileLogo") {
                    out.push_back(image);
                }
            }
            stack.push_back(child);
        }
    }
}

void ProcessStartTree();

// Queues one scan on the Start menu's thread. Several requests made before it
// runs are merged into that one scan.
void ScheduleStartScan(bool force) {
    if (g_unloading) {
        return;
    }
    if (force) {
        g_startForceRescan = true;
    }

    auto dispatcher = CopyStartDispatcher();
    if (!dispatcher) {
        return;
    }
    if (g_startScanPending.exchange(true)) {
        return;
    }

    try {
        dispatcher.RunAsync(wcore::CoreDispatcherPriority::Normal, [] {
            g_startScanPending = false;
            if (g_unloading) {
                return;
            }
            ProcessStartTree();
        });
    } catch (...) {
        g_startScanPending = false;
    }
}

// Subscribes to the events that tell us the Start menu changed. Runs on the
// Start menu's thread.
void EnsureStartEvents(wux::Window const& window) {
    if (!g_startWindow) {
        g_startWindow = window;
        {
            std::lock_guard<std::mutex> lock(g_startMutex);
            g_startDispatcher = window.Dispatcher();
        }
        g_visibilityToken = window.VisibilityChanged(
            [](wf::IInspectable const&, wcore::VisibilityChangedEventArgs const& args) {
                if (args.Visible() && !g_unloading) {
                    // Apply right away so the original icons do not show.
                    g_startForceRescan = true;
                    ProcessStartTree();
                }
            });
    }

    if (!g_startLayoutRoot) {
        if (auto root = window.Content().try_as<wux::FrameworkElement>()) {
            g_startLayoutRoot = root;
            g_layoutToken = root.LayoutUpdated(
                [](wf::IInspectable const&, wf::IInspectable const&) {
                    ScheduleStartScan(false);
                });
        }
    }
}

void ProcessStartTree() {
    try {
        auto window = wux::Window::Current();
        if (!window) {
            return;
        }

        EnsureStartEvents(window);

        bool force = g_startForceRescan.exchange(false);
        if (!window.Visible() && !force) {
            return;
        }

        Settings s = GetSettings();
        bool light = IsLightTheme(s);

        std::vector<wuc::Image> images;
        if (auto root = window.Content().try_as<wux::DependencyObject>()) {
            CollectStartImages(root, images);
        }

        auto popups = wuxm::VisualTreeHelper::GetOpenPopups(window);
        for (uint32_t i = 0; i < popups.Size(); i++) {
            auto popup = popups.GetAt(i);
            if (!popup.IsOpen()) {
                continue;
            }
            if (auto child = popup.Child().try_as<wux::DependencyObject>()) {
                CollectStartImages(child, images);
            }
        }

        for (auto const& image : images) {
            try {
                ProcessStartImage(image, s, light);
            } catch (...) {
            }
        }

        PruneApplied();
    } catch (...) {
        Wh_Log(L"ProcessStartTree error: %08X", winrt::to_hresult());
    }
}

void InstallStart() {
    bool expected = false;
    if (!g_startInstalled.compare_exchange_strong(expected, true)) {
        return;
    }

    try {
        g_startForceRescan = true;
        ProcessStartTree();
    } catch (...) {
        g_startInstalled = false;
        Wh_Log(L"InstallStart error: %08X", winrt::to_hresult());
    }
}

void UninstallStart() {
    try {
        if (g_startLayoutRoot) {
            try {
                g_startLayoutRoot.LayoutUpdated(g_layoutToken);
            } catch (...) {
            }
            g_startLayoutRoot = nullptr;
        }
        if (g_startWindow) {
            try {
                g_startWindow.VisibilityChanged(g_visibilityToken);
            } catch (...) {
            }
            g_startWindow = nullptr;
        }
        {
            std::lock_guard<std::mutex> lock(g_startMutex);
            g_startDispatcher = nullptr;
        }
        RestoreAll();
    } catch (...) {
        Wh_Log(L"UninstallStart error: %08X", winrt::to_hresult());
    }
    g_startInstalled = false;
}

using RunFromWindowThreadProc_t = void(WINAPI*)(PVOID parameter);

bool RunFromWindowThread(HWND hWnd,
                         RunFromWindowThreadProc_t proc,
                         PVOID procParam) {
    static const UINT runFromWindowThreadRegisteredMsg =
        RegisterWindowMessage(L"Windhawk_RunFromWindowThread_" WH_MOD_ID);

    struct RUN_FROM_WINDOW_THREAD_PARAM {
        RunFromWindowThreadProc_t proc;
        PVOID procParam;
    };

    DWORD dwThreadId = GetWindowThreadProcessId(hWnd, nullptr);
    if (dwThreadId == 0) {
        return false;
    }

    if (dwThreadId == GetCurrentThreadId()) {
        proc(procParam);
        return true;
    }

    HHOOK hook = SetWindowsHookEx(
        WH_CALLWNDPROC,
        [](int nCode, WPARAM wParam, LPARAM lParam) -> LRESULT {
            if (nCode == HC_ACTION) {
                const CWPSTRUCT* cwp = (const CWPSTRUCT*)lParam;
                if (cwp->message == runFromWindowThreadRegisteredMsg) {
                    auto* param = (RUN_FROM_WINDOW_THREAD_PARAM*)cwp->lParam;
                    param->proc(param->procParam);
                }
            }
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        },
        nullptr, dwThreadId);
    if (!hook) {
        return false;
    }

    RUN_FROM_WINDOW_THREAD_PARAM param{proc, procParam};
    SendMessage(hWnd, runFromWindowThreadRegisteredMsg, 0, (LPARAM)&param);
    UnhookWindowsHookEx(hook);
    return true;
}

HWND GetCoreWnd() {
    HWND coreWnd = nullptr;
    EnumWindows(
        [](HWND hWnd, LPARAM lParam) -> BOOL {
            DWORD dwProcessId = 0;
            if (!GetWindowThreadProcessId(hWnd, &dwProcessId) ||
                dwProcessId != GetCurrentProcessId()) {
                return TRUE;
            }

            WCHAR className[32];
            if (!GetClassName(hWnd, className, ARRAYSIZE(className))) {
                return TRUE;
            }

            if (_wcsicmp(className, L"Windows.UI.Core.CoreWindow") == 0) {
                *(HWND*)lParam = hWnd;
                return FALSE;
            }
            return TRUE;
        },
        (LPARAM)&coreWnd);
    return coreWnd;
}

void OnWindowCreated(HWND hWnd, LPCWSTR lpClassName) {
    BOOL textualClassName = ((ULONG_PTR)lpClassName & ~(ULONG_PTR)0xffff) != 0;
    if (!textualClassName ||
        _wcsicmp(lpClassName, L"Windows.UI.Core.CoreWindow") != 0) {
        return;
    }
    RunFromWindowThread(hWnd, [](PVOID) { InstallStart(); }, nullptr);
}

using CreateWindowInBand_t = HWND(WINAPI*)(DWORD dwExStyle,
                                           LPCWSTR lpClassName,
                                           LPCWSTR lpWindowName,
                                           DWORD dwStyle,
                                           int X,
                                           int Y,
                                           int nWidth,
                                           int nHeight,
                                           HWND hWndParent,
                                           HMENU hMenu,
                                           HINSTANCE hInstance,
                                           PVOID lpParam,
                                           DWORD dwBand);
CreateWindowInBand_t CreateWindowInBand_Original;
HWND WINAPI CreateWindowInBand_Hook(DWORD dwExStyle,
                                    LPCWSTR lpClassName,
                                    LPCWSTR lpWindowName,
                                    DWORD dwStyle,
                                    int X,
                                    int Y,
                                    int nWidth,
                                    int nHeight,
                                    HWND hWndParent,
                                    HMENU hMenu,
                                    HINSTANCE hInstance,
                                    PVOID lpParam,
                                    DWORD dwBand) {
    HWND hWnd = CreateWindowInBand_Original(
        dwExStyle, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight,
        hWndParent, hMenu, hInstance, lpParam, dwBand);
    if (hWnd) {
        OnWindowCreated(hWnd, lpClassName);
    }
    return hWnd;
}

using CreateWindowInBandEx_t = HWND(WINAPI*)(DWORD dwExStyle,
                                             LPCWSTR lpClassName,
                                             LPCWSTR lpWindowName,
                                             DWORD dwStyle,
                                             int X,
                                             int Y,
                                             int nWidth,
                                             int nHeight,
                                             HWND hWndParent,
                                             HMENU hMenu,
                                             HINSTANCE hInstance,
                                             PVOID lpParam,
                                             DWORD dwBand,
                                             DWORD dwTypeFlags);
CreateWindowInBandEx_t CreateWindowInBandEx_Original;
HWND WINAPI CreateWindowInBandEx_Hook(DWORD dwExStyle,
                                      LPCWSTR lpClassName,
                                      LPCWSTR lpWindowName,
                                      DWORD dwStyle,
                                      int X,
                                      int Y,
                                      int nWidth,
                                      int nHeight,
                                      HWND hWndParent,
                                      HMENU hMenu,
                                      HINSTANCE hInstance,
                                      PVOID lpParam,
                                      DWORD dwBand,
                                      DWORD dwTypeFlags) {
    HWND hWnd = CreateWindowInBandEx_Original(
        dwExStyle, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight,
        hWndParent, hMenu, hInstance, lpParam, dwBand, dwTypeFlags);
    if (hWnd) {
        OnWindowCreated(hWnd, lpClassName);
    }
    return hWnd;
}

// ===========================================================================
// Change watcher: theme, icon folders and aliases file (no polling)
// ===========================================================================

bool g_isExplorer = false;
bool g_isStartHost = false;

std::atomic<int> g_lastLight{-1};
HANDLE g_watcherStop = nullptr;
HANDLE g_watcherThread = nullptr;

// Re-applies everything in the process this instance runs in.
void RefreshAll() {
    if (g_isExplorer) {
        RefreshTaskbar();
    } else if (g_isStartHost) {
        ScheduleStartScan(true);
    }
}

std::wstring ParentDir(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"" : path.substr(0, pos);
}

void OnThemeSignal() {
    Settings s = GetSettings();
    int light = IsLightTheme(s) ? 1 : 0;
    if (g_lastLight.exchange(light) != light) {
        Wh_Log(L"Theme changed to %s", light ? L"light" : L"dark");
        RefreshAll();
    }
}

void OnFilesChanged() {
    Settings s = GetSettings();
    ClearFileCache();
    LoadAliases(s.aliasesFile);
    RefreshAll();
}

DWORD WINAPI WatcherThread(LPVOID) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    Settings s = GetSettings();

    // Theme: registry change notification, signalled through an event.
    HKEY themeKey = nullptr;
    HANDLE themeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    bool themeArmed = false;
    if (themeEvent &&
        RegOpenKeyExW(HKEY_CURRENT_USER, kPersonalizeKey, 0, KEY_NOTIFY | KEY_READ,
                      &themeKey) == ERROR_SUCCESS) {
        themeArmed = RegNotifyChangeKeyValue(themeKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET,
                                             themeEvent, TRUE) == ERROR_SUCCESS;
    }
    if (!themeArmed) {
        Wh_Log(L"Could not watch the theme registry key");
    }

    // Folders: one change notification per distinct directory.
    std::vector<HANDLE> folderHandles;
    std::vector<std::wstring> watched;
    auto watchDir = [&](const std::wstring& dir) {
        if (dir.empty()) {
            return;
        }
        std::wstring lower = iconname::Lower(dir);
        if (std::find(watched.begin(), watched.end(), lower) != watched.end()) {
            return;
        }
        watched.push_back(lower);

        HANDLE handle = FindFirstChangeNotificationW(
            dir.c_str(), FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE |
                FILE_NOTIFY_CHANGE_SIZE);
        if (handle == INVALID_HANDLE_VALUE) {
            Wh_Log(L"Could not watch folder (does it exist?): %s", dir.c_str());
            return;
        }
        folderHandles.push_back(handle);
    };
    watchDir(s.lightFolder);
    watchDir(s.darkFolder);
    watchDir(ParentDir(s.aliasesFile));

    std::vector<HANDLE> waits;
    waits.push_back(g_watcherStop);
    size_t themeIndex = (size_t)-1;
    if (themeArmed) {
        themeIndex = waits.size();
        waits.push_back(themeEvent);
    }
    size_t folderBase = waits.size();
    for (HANDLE handle : folderHandles) {
        waits.push_back(handle);
    }

    for (;;) {
        DWORD result = WaitForMultipleObjects((DWORD)waits.size(), waits.data(),
                                              FALSE, INFINITE);
        if (result == WAIT_OBJECT_0) {
            break;
        }

        size_t index = result - WAIT_OBJECT_0;
        if (result >= WAIT_OBJECT_0 + waits.size()) {
            break;  // wait failed
        }

        if (index == themeIndex) {
            // Re-arm first so a change that happens while we work is not lost.
            RegNotifyChangeKeyValue(themeKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET,
                                    themeEvent, TRUE);
            OnThemeSignal();
        } else if (index >= folderBase) {
            // A file copy produces several notifications: let them settle, then
            // re-arm and handle them as one.
            if (WaitForSingleObject(g_watcherStop, 150) == WAIT_OBJECT_0) {
                break;
            }
            FindNextChangeNotification(waits[index]);
            OnFilesChanged();
        }
    }

    for (HANDLE handle : folderHandles) {
        FindCloseChangeNotification(handle);
    }
    if (themeKey) {
        RegCloseKey(themeKey);
    }
    if (themeEvent) {
        CloseHandle(themeEvent);
    }

    winrt::uninit_apartment();
    return 0;
}

void StopWatcher() {
    if (g_watcherThread) {
        SetEvent(g_watcherStop);
        WaitForSingleObject(g_watcherThread, 10000);
        CloseHandle(g_watcherThread);
        g_watcherThread = nullptr;
    }
    if (g_watcherStop) {
        CloseHandle(g_watcherStop);
        g_watcherStop = nullptr;
    }
}

void StartWatcher() {
    StopWatcher();
    g_watcherStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_watcherStop) {
        return;
    }
    g_lastLight = IsLightTheme(GetSettings()) ? 1 : 0;
    g_watcherThread = CreateThread(nullptr, 0, WatcherThread, nullptr, 0, nullptr);
}

// ===========================================================================
// Mod entry points
// ===========================================================================

void DetectProcess() {
    WCHAR path[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, path, ARRAYSIZE(path))) {
        return;
    }
    PCWSTR name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    g_isExplorer = _wcsicmp(name, L"explorer.exe") == 0;
    g_isStartHost = _wcsicmp(name, L"StartMenuExperienceHost.exe") == 0;
}

BOOL Wh_ModInit() {
    Wh_Log(L"Initializing");
    g_unloading = false;

    LoadSettings();
    DetectProcess();

    if (g_isExplorer) {
        if (HMODULE module = GetTaskbarViewModuleHandle()) {
            g_taskbarViewDllLoaded = true;
            if (!HookTaskbarViewDllSymbols(module)) {
                return FALSE;
            }
        } else {
            Wh_Log(L"Taskbar view module not loaded yet");
            HMODULE kernelBase = GetModuleHandle(L"kernelbase.dll");
            auto pLoadLibraryExW =
                (decltype(&LoadLibraryExW))GetProcAddress(kernelBase, "LoadLibraryExW");
            WindhawkUtils::SetFunctionHook(pLoadLibraryExW, LoadLibraryExW_Hook,
                                           &LoadLibraryExW_Original);
        }
    } else if (g_isStartHost) {
        HMODULE user32Module =
            LoadLibraryEx(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (user32Module) {
            if (void* createWindowInBand =
                    (void*)GetProcAddress(user32Module, "CreateWindowInBand")) {
                Wh_SetFunctionHook(createWindowInBand,
                                   (void*)CreateWindowInBand_Hook,
                                   (void**)&CreateWindowInBand_Original);
            }
            if (void* createWindowInBandEx =
                    (void*)GetProcAddress(user32Module, "CreateWindowInBandEx")) {
                Wh_SetFunctionHook(createWindowInBandEx,
                                   (void*)CreateWindowInBandEx_Hook,
                                   (void**)&CreateWindowInBandEx_Original);
            }
        }
    }

    return TRUE;
}

void Wh_ModAfterInit() {
    if (g_isStartHost) {
        HWND coreWnd = GetCoreWnd();
        if (coreWnd) {
            RunFromWindowThread(coreWnd, [](PVOID) { InstallStart(); }, nullptr);
        } else {
            InstallStart();
        }
    }

    if (g_isExplorer || g_isStartHost) {
        StartWatcher();
    }
}

void Wh_ModUninit() {
    Wh_Log(L"Uninitializing");
    g_unloading = true;

    StopWatcher();

    if (g_isExplorer) {
        UninitTaskbar();
    } else if (g_isStartHost) {
        auto dispatcher = CopyStartDispatcher();

        HWND coreWnd = GetCoreWnd();
        if (coreWnd) {
            RunFromWindowThread(coreWnd, [](PVOID) { UninstallStart(); }, nullptr);
        } else {
            UninstallStart();
        }

        // Runs after every scan queued before this point.
        if (dispatcher) {
            try {
                dispatcher.RunAsync(wcore::CoreDispatcherPriority::Low, [] {}).get();
            } catch (...) {
            }
        }
    }
}

void Wh_ModSettingsChanged() {
    StopWatcher();
    LoadSettings();
    if (g_isExplorer || g_isStartHost) {
        StartWatcher();
    }
    RefreshAll();
}