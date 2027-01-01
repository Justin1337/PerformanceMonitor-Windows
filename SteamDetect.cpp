#include "SteamDetect.h"
#include "Includes.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cwctype>
#include <string_view>
#include <shlobj.h>
#include <roapi.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
    namespace fs = std::filesystem;
    using Text = std::wstring;

    Text Lower(Text text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return wchar_t(towlower(c)); });
        return text;
    }

    // Accept only absolute drive paths from manifests.
    bool SafePath(const fs::path& path)
    {
        const auto& text = path.native();
        if (text.size() < 3 || text.size() > 2000 || !iswalpha(text[0]) || text[1] != L':' ||
            (text[2] != L'\\' && text[2] != L'/') || text.find_first_of(L":*?\"<>|", 2) != text.npos ||
            std::any_of(text.begin(), text.end(), [](wchar_t c){ return c < L' '; })) return false;
        for (const auto& piece : path.relative_path())
            if (!piece.empty() && (piece.native().back() == L'.' || piece.native().back() == L' ')) return false;
        return true;
    }

    // Reject remote drives, offline folders and reparse points along the path.
    bool LocalDirectory(const fs::path& path)
    {
        if (!SafePath(path)) return false;
        fs::path current = path.root_path();
        current.make_preferred();
        const auto drive = GetDriveTypeW(current.c_str());
        if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE) return false;
        for (const auto& piece : path.relative_path())
        {
            if (piece.empty()) continue;
            current /= piece;
            const auto attr = GetFileAttributesW(current.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
                (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE))) return false;
        }
        return true;
    }

    bool LocalFile(const fs::path& path)
    {
        const auto attr = GetFileAttributesW(path.c_str());
        return attr != INVALID_FILE_ATTRIBUTES &&
            !(attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE));
    }

    // A launcher may still be writing a manifest. Reject malformed UTF-8.
    Text Decode(std::string_view input)
    {
        if (input.substr(0, 3) == "\xEF\xBB\xBF") input.remove_prefix(3);
        if (input.empty() || input.size() > 4194304 || input.find('\0') != input.npos) return {};
        const int n = static_cast<int>(input.size());
        const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), n, nullptr, 0);
        if (!size) return {};
        Text result(size, 0);
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), n,
                                result.data(), size) != size) return {};
        return result;
    }

    Text Read(const fs::path& path)
    {
        if (!LocalFile(path)) return {};
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        const std::streamoff n = input.tellg();
        if (n <= 0 || n > 4194304) return {};
        std::string bytes(static_cast<size_t>(n), '\0');
        if (!input.seekg(0).read(bytes.data(), n)) return {};
        return Decode(bytes);
    }

    struct Entry
    {
        Text key, value;
        std::vector<Entry> children;
        bool block = false;
        // Duplicate keys are ambiguous.
        Text Field(const wchar_t* name) const
        {
            const Entry* hit = nullptr;
            for (const auto& entry : children)
                if (!_wcsicmp(entry.key.c_str(), name))
                {
                    if (hit || entry.block) return {};
                    hit = &entry;
                }
            return hit ? hit->value : Text{};
        }
    };

    // Bound nesting and node count. Read path and appid only in their own block.
    struct Parser
    {
        const Text& input;
        size_t pos = 0, nodes = 0;

        wchar_t Next()
        {
            while (pos < input.size())
            {
                if (iswspace(input[pos])) { ++pos; continue; }
                if (input.compare(pos, 2, L"//") != 0) return input[pos];
                while (pos < input.size() && input[pos] != L'\n') ++pos;
            }
            return 0;
        }

        bool String(Text& out)
        {
            if (Next() != L'"') return false;
            ++pos;
            while (pos < input.size())
            {
                wchar_t c = input[pos++];
                if (c == L'"') return true;
                if (c < L' ') return false;
                // Older Steam paths may contain single backslashes.
                if (c == L'\\' && pos < input.size() &&
                    (input[pos] == L'\\' || input[pos] == L'"')) c = input[pos++];
                out.push_back(c);
            }
            return false;
        }

        bool Parse(Entry& entry, int depth = 0)
        {
            if (depth > 24 || ++nodes > 65000 || !String(entry.key)) return false;
            if (Next() != L'{') return String(entry.value);
            ++pos;
            entry.block = true;
            while (Next() != L'}')
            {
                entry.children.emplace_back();
                if (!Parse(entry.children.back(), depth + 1)) return false;
            }
            ++pos;
            return true;
        }

        bool Root(const wchar_t* name, Entry& result)
        {
            return Parse(result) && result.block && !_wcsicmp(result.key.c_str(), name) && !Next();
        }
    };

    bool Number(const Text& text, uint32_t& result)
    {
        if (text.empty()) return false;
        uint32_t n = 0;
        for (auto c : text)
        {
            if (c < L'0' || c > L'9') return false;
            const auto digit = static_cast<unsigned>(c - L'0');
            if (n > (UINT32_MAX - digit) / 10) return false;
            n = n * 10 + digit;
        }
        result = n;
        return true;
    }

    // Validate and deduplicate both legacy and current library entries.
    std::vector<fs::path> Libraries(const Text& root, const Text& vdf)
    {
        std::vector<fs::path> dirs;
        auto add = [&](Text value)
        {
            std::replace(value.begin(), value.end(), L'/', L'\\');
            fs::path path(value);
            if (!SafePath(path)) return;
            path = (path / L"steamapps").lexically_normal();
            for (const auto& known : dirs) if (!_wcsicmp(known.c_str(), path.c_str())) return;
            if (dirs.size() < 128) dirs.push_back(path);
        };
        add(root);
        Entry tree;
        if (Parser{vdf}.Root(L"libraryfolders", tree))
            for (const auto& item : tree.children)
            {
                uint32_t index = 0;
                if (Number(item.key, index)) add(item.block ? item.Field(L"path") : item.value);
            }
        return dirs;
    }

    bool Manifest(const Text& text, uint32_t expectedId, const fs::path& directory, SteamGame& game)
    {
        Entry tree;
        if (!Parser{text}.Root(L"AppState", tree)) return false;
        const Text folder = tree.Field(L"installdir");
        // installdir must name a direct child of common.
        if (folder.empty() || folder.back() == L'.' || folder.back() == L' ' ||
            folder.find_first_of(L":*?\"<>|/\\") != folder.npos) return false;
        if (!expectedId || !Number(tree.Field(L"appid"), game.appId) || game.appId != expectedId)
            return false;
        const auto state = tree.Field(L"StateFlags");
        uint32_t flags = 0;
        if (!state.empty() && (!Number(state, flags) || !(flags & 4u))) return false;
        game.name = tree.Field(L"name");
        game.installDir = directory / L"common" / folder;
        return !game.name.empty();
    }

    // Read installation metadata only. Never invoke launch or uninstall commands.
    Text Registry(HKEY hive, const Text& path, const wchar_t* name, DWORD view = 0)
    {
        wchar_t value[4096]{};
        DWORD bytes = sizeof(value);
        return RegGetValueW(hive, path.c_str(), name, RRF_RT_REG_SZ | view, nullptr,
                            value, &bytes) == ERROR_SUCCESS ? value : Text{};
    }

    bool CandidateName(Text name)
    {
        name = Lower(name);
        if (name.size() <= 4 || name.compare(name.size() - 4, 4, L".exe")) return false;
        for (auto part : {L"launcher", L"helper", L"crash", L"unins", L"updater", L"anticheat",
                          L"battleye", L"_be.exe", L"_eac", L"start_protected_game", L"easyanticheat",
                          L"bootstrapper", L"setup", L"redist", L"installscript", L"webview", L"cefsubprocess",
                          L"benchmark", L"configurator", L"dxdiag", L"diagnostic", L"dedicatedserver",
                          L"reporter", L"editor.exe", L"monitoring.exe", L"supporttool", L"unitycrashhandler"})
            if (name.find(part) != name.npos) return false;
        return name != L"steam.exe" && name != L"install.exe" && name != L"update.exe" &&
               name != L"uplay.exe" && name != L"galaxyclient.exe" && name != L"start.exe";
    }

    // Keep absolute and relative executable hints inside the installation.
    bool Within(const fs::path& directory, const fs::path& file)
    {
        if (!SafePath(file)) return false;
        const Text base = Lower(directory.native()) + L"\\";
        return !Lower(file.native()).compare(0, base.size(), base);
    }

    // Prefer Unreal shipping binaries over root-level bootstrap executables.
    void Candidates(SteamGame& game, const Text& hint)
    {
        struct Choice { Text path; int rank; uintmax_t bytes; };
        std::vector<Choice> choices;
        const fs::path root(game.installDir);
        const auto title = Lower(game.name);
        auto add = [&](const fs::path& file, bool advertised)
        {
            const Text name = Lower(file.filename());
            if (!CandidateName(name) || !Within(root, file) || !LocalFile(file)) return;
            std::error_code ec;
            const auto bytes = fs::file_size(file, ec);
            if (ec || bytes == 0) return;
            int rank = advertised ? 40 : 0;
            if (name.find(L"-shipping.exe") != name.npos) rank += 80;
            if (Lower(file.stem()) == title) rank += 12;
            if (file.parent_path() == root) rank += 4;
            if (name.find(L"win64") != name.npos || name.find(L"x64") != name.npos) rank += 3;
            if (name.find(L"server") != name.npos || name.find(L"config") != name.npos) rank -= 30;
            if (choices.size() < 128) choices.push_back({file, rank, bytes});
        };
        if (!hint.empty())
        {
            auto path = fs::path(hint).make_preferred();
            if (path.is_relative() && !path.has_root_name() && !path.has_root_directory()) path = root / path;
            if (Within(root, path) && LocalDirectory(path.parent_path())) add(path, true);
        }
        // Inspect known binary folders only, at most four levels deep.
        struct Folder { fs::path path; unsigned level; };
        std::vector<Folder> folders{{root, 0}};
        unsigned visited = 0, projectChecks = 0;
        for (size_t i = 0; i < folders.size() && visited < 8192; ++i)
        {
            const auto folder = folders[i];
            std::error_code ec;
            for (fs::directory_iterator it(folder.path, ec), end; !ec && it != end; it.increment(ec))
            {
                if (++visited > 8192) break;
                const auto& path = it->path();
                if (!_wcsicmp(path.extension().c_str(), L".exe")) { add(path, false); continue; }
                if (folder.level >= 4 || folders.size() >= 32 || !it->is_directory(ec))
                {
                    ec.clear();
                    continue;
                }
                const auto name = Lower(path.filename());
                bool binary = false;
                for (auto part : {L"bin", L"bin32", L"bin64", L"binaries", L"win32", L"win64",
                                  L"win_x64", L"win_x86", L"x64", L"x86", L"game", L"wingdk",
                                  L"retail", L"_retail_", L"release", L"client"})
                    if (name == part) { binary = true; break; }
                if (binary && LocalDirectory(path)) folders.push_back({path, folder.level + 1});
                else if (!folder.level && name != L"engine" && name != L".egstore" && projectChecks++ < 32)
                {
                    const auto project = path / L"Binaries";
                    if (LocalDirectory(project)) folders.push_back({project, 2});
                }
            }
        }
        std::sort(choices.begin(), choices.end(), [](const Choice& a, const Choice& b)
        {
            if (a.rank != b.rank) return a.rank > b.rank;
            if (a.bytes != b.bytes) return a.bytes > b.bytes;
            return _wcsicmp(a.path.c_str(), b.path.c_str()) < 0;
        });
        for (const auto& item : choices)
        {
            if (std::none_of(game.candidates.begin(), game.candidates.end(),
                [&](const Text& x){ return !_wcsicmp(x.c_str(), item.path.c_str()); }))
                game.candidates.push_back(item.path);
            if (game.candidates.size() == 12) break;
        }
        if (!game.candidates.empty()) game.exePath = game.candidates.front();
    }

    using Games = std::vector<SteamGame>;
    void Include(Games& games, SteamGame game, const Text& launcher, const Text& hint = {})
    {
        fs::path dir(game.installDir);
        if (!SafePath(dir)) return;
        dir = dir.make_preferred().lexically_normal();
        if (dir.filename().empty()) dir = dir.parent_path();
        if (dir == dir.root_path() || !LocalDirectory(dir)) return;
        game.installDir = dir;
        if (game.name.empty()) game.name = dir.filename();
        if (game.name.empty() || game.name.size() > 512 || std::any_of(game.name.begin(), game.name.end(),
            [](wchar_t c){ return c < L' ' || (c >= 0x202a && c <= 0x202e); })) return;
        for (const auto& known : games)
            if ((game.appId && game.appId == known.appId) ||
                !_wcsicmp(known.installDir.c_str(), game.installDir.c_str())) return;
        game.launcher = launcher;
        game.displayName = game.name;
        Candidates(game, hint);
        games.push_back(std::move(game));
    }

    void Sort(Games& games)
    {
        std::sort(games.begin(), games.end(), [](const auto& a, const auto& b)
        {
            const auto byName = _wcsicmp(a.displayName.c_str(), b.displayName.c_str());
            if (byName) return byName < 0;
            if (a.launcher != b.launcher) return a.launcher < b.launcher;
            return a.installDir < b.installDir;
        });
    }

    void Steam(Games& games)
    {
        const Text key = L"Software\\Valve\\Steam";
        auto root = Registry(HKEY_CURRENT_USER, key, L"SteamPath");
        auto defaults = Libraries(root, {});
        if (defaults.empty() || !LocalDirectory(defaults.front()))
        {
            root = Registry(HKEY_LOCAL_MACHINE, key, L"InstallPath", RRF_SUBKEY_WOW6432KEY);
            defaults = Libraries(root, {});
        }
        if (defaults.empty() || !LocalDirectory(defaults.front())) return;
        for (const auto& dir : Libraries(root, Read(defaults.front() / L"libraryfolders.vdf")))
        {
            if (!LocalDirectory(dir / L"common")) continue;
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                const auto& file = it->path();
                if (_wcsicmp(file.extension().c_str(), L".acf")) continue;
                const auto stem = file.stem().wstring();
                uint32_t appId = 0;
                // Skip Steamworks Common Redistributables.
                if (stem.compare(0, 12, L"appmanifest_") || !Number(stem.substr(12), appId) || appId == 228980) continue;
                SteamGame game;
                if (Manifest(Read(file), appId, dir, game)) Include(games, std::move(game), L"Steam");
            }
        }
    }

    struct Apartment
    {
        const HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
        ~Apartment() { if (SUCCEEDED(result)) RoUninitialize(); }
        bool usable() const { return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE; }
    };

    // Extract game metadata only. Ignore launch arguments and account fields.
    bool EpicManifest(const Text& text, SteamGame& game, Text& hint)
    {
        try
        {
            using namespace winrt::Windows::Data::Json;
            // The Windows Runtime apartment ends after each library scan.
            // Keep the JSON factory local to that apartment.
            const auto factory=winrt::try_get_activation_factory<JsonObject,IJsonObjectStatics>();
            if (!factory) return false;
            const auto json = factory.Parse(text);
            auto field = [&](const wchar_t* name) -> Text
            {
                return json.HasKey(name) ? Text(json.GetNamedString(name)) : Text{};
            };
            if (json.GetNamedBoolean(L"bIsIncompleteInstall") ||
                (json.HasKey(L"bIsApplication") && !json.GetNamedBoolean(L"bIsApplication")) ||
                (json.HasKey(L"bIsExecutable") && !json.GetNamedBoolean(L"bIsExecutable"))) return false;
            const auto type = Lower(field(L"TechnicalType"));
            if (!type.empty() && type.find(L"game") == type.npos) return false;
            const auto main = field(L"MainGameAppName");
            if (!main.empty() && main != field(L"AppName")) return false;
            game.name = field(L"DisplayName");
            game.installDir = field(L"InstallLocation");
            hint = field(L"LaunchExecutable");
            return !game.name.empty() && SafePath(game.installDir);
        }
        catch (const winrt::hresult_error&) { return false; }
    }

    void Epic(Games& games)
    {
        Apartment apartment;
        if (!apartment.usable()) return;
        PWSTR programData = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DONT_VERIFY, nullptr, &programData))) return;
        fs::path directory(programData);
        CoTaskMemFree(programData);
        directory /= LR"(Epic\EpicGamesLauncher\Data\Manifests)";
        if (!LocalDirectory(directory)) return;
        std::error_code ec;
        for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
        {
            const auto& file = it->path();
            if (_wcsicmp(file.extension().c_str(), L".item")) continue;
            SteamGame game;
            Text hint;
            if (EpicManifest(Read(file), game, hint)) Include(games, std::move(game), L"Epic Games", hint);
        }
    }

    // Check GOG and Ubisoft Connect registration against existing folders.
    void InstalledKeys(Games& games, HKEY hive, bool gog, bool wow32)
    {
        const Text root = gog ? LR"(SOFTWARE\GOG.com\Games)" : LR"(SOFTWARE\Ubisoft\Launcher\Installs)";
        const DWORD view = wow32 ? RRF_SUBKEY_WOW6432KEY : RRF_SUBKEY_WOW6464KEY;
        struct Key { HKEY h{}; ~Key() { if (h) RegCloseKey(h); } } key;
        if (RegOpenKeyExW(hive, root.c_str(), 0, KEY_ENUMERATE_SUB_KEYS |
            (wow32 ? KEY_WOW64_32KEY : KEY_WOW64_64KEY), &key.h) != ERROR_SUCCESS) return;
        for (DWORD i = 0; i < 8192; ++i)
        {
            wchar_t name[256]{};
            DWORD length = _countof(name);
            if (RegEnumKeyExW(key.h, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            const Text id(name, length);
            const Text subkey = root + L"\\" + id;
            SteamGame game;
            game.installDir = Registry(hive, subkey, gog ? L"path" : L"InstallDir", view);
            if (game.installDir.empty()) continue;
            Text hint;
            if (gog)
            {
                game.name = Registry(hive, subkey, L"gameName", view);
                hint = Registry(hive, subkey, L"exe", view);
            }
            else
            {
                const Text title = LR"(SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Uplay Install )" + id;
                game.name = Registry(hive, title, L"DisplayName", view);
            }
            Include(games, std::move(game), gog ? L"GOG" : L"Ubisoft Connect", hint);
        }
    }
}

std::vector<SteamGame> SteamDetectInstalledGames()
{
    Games list;
    Steam(list);
    Sort(list);
    return list;
}

std::vector<SteamGame> DetectInstalledGames()
{
    Games list;
    Steam(list);
    Epic(list);
    for (auto hive : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER })
        for (const bool wow32 : { true, false })
        {
            InstalledKeys(list, hive, true, wow32);
            InstalledKeys(list, hive, false, wow32);
        }
    Sort(list);
    return list;
}
