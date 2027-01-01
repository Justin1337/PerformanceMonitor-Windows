#pragma once
#include "Modern.h"
#include "SteamDetect.h"
#include <filesystem>
#include <cwctype>
#include <utility>

namespace GamePicker {
struct Preferences {
    bool all{};
    std::vector<std::wstring> included, excluded;
};
namespace Detail {
using Text = std::wstring;
inline constexpr wchar_t ClassName[] = L"LM_GamePicker";
enum : int { Search = 2101, Games, Executable, Browse, SelectedMode, AllMode, Width = 480, Height = 616 };

inline bool same(const Text& a, const Text& b) {
    return !a.empty() && !b.empty() && !_wcsicmp(a.c_str(), b.c_str());
}
inline bool inside(const Text& file, const Text& folder) {
    return !folder.empty() && file.size() > folder.size() && file[folder.size()] == L'\\' &&
        !_wcsnicmp(file.c_str(), folder.c_str(), folder.size());
}
inline bool contains(const Text& text, const Text& query) {
    return query.empty() || FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,
        FIND_FROMSTART | NORM_IGNORECASE, text.c_str(), -1, query.c_str(), -1,
        nullptr, nullptr, nullptr, 0) >= 0;
}
// Saved paths can outlive a launcher update. Check path policy separately
// from whether the executable is currently installed.
inline bool gamePath(const Text& file) {
    if (file.size()<7 || file.size()>2000 || file[1]!=L':' || file[2]!=L'\\' ||
        file.find_first_of(L":*?\"<>|/\r\n",2)!=Text::npos || file.find(L"\\..\\")!=Text::npos) return false;
    Text path=file;
    std::transform(path.begin(),path.end(),path.begin(),[](wchar_t c){return wchar_t(towlower(c));});
    const auto name=path.substr(path.find_last_of(L'\\')+1);
    if (name.size()<5 || name.substr(name.size()-4)!=L".exe" || path.find(L"\\windows\\")!=Text::npos) return false;
    for (auto part : {L"launcher",L"helper",L"updater",L"crash",L"chrome",L"firefox",L"msedge",
        L"brave",L"opera.exe",L"browser",L"vlc.exe",L"monitoring.exe",L"steam.exe",L"anticheat",
        L"battleye",L"discord",L"teams.exe",L"webview"})
        if (name.find(part)!=Text::npos) return false;
    return true;
}
inline bool usable(const Text& file) {
    if (!gamePath(file)) return false;
    auto name=file.substr(file.find_last_of(L'\\')+1);
    std::transform(name.begin(),name.end(),name.begin(),[](wchar_t c){return wchar_t(towlower(c));});
    for (auto part : {L"unins",L"setup",L"redist",L"_eac",L"_be.exe",
        L"start_protected_game",L"bootstrapper",L"installer",L"cefsubprocess"})
        if (name.find(part)!=Text::npos) return false;
    const auto drive=GetDriveTypeW(file.substr(0,3).c_str());
    if (drive!=DRIVE_FIXED && drive!=DRIVE_REMOVABLE) return false;
    const auto attr=GetFileAttributesW(file.c_str());
    return attr!=INVALID_FILE_ATTRIBUTES && !(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE));
}
inline bool member(const SteamGame& game,const Text& file) {
    return std::any_of(game.candidates.begin(),game.candidates.end(),[&](const Text& x){return same(file,x);});
}
// Exclusions follow an installation even if a patch replaced its executable.
// Manually added programs in the same folder remain independent.
inline bool belongs(const SteamGame& game,const Text& file) {
    return member(game,file) || (game.launcher!=L"Manual" && inside(file,game.installDir));
}
inline void removeTitle(std::vector<Text>& paths,const SteamGame& game) {
    paths.erase(std::remove_if(paths.begin(),paths.end(),[&](const Text& file){return belongs(game,file);}),paths.end());
}

// All state belongs to this invocation. List indices refer to the filtered
// view, never directly to the catalog or to a previously selected file.
struct Picker {
    HWND owner{}, window{}, search{}, list{}, exe{}, accept{};
    Modern::Theme theme;
    std::vector<SteamGame> catalog;
    std::vector<size_t> visible;
    SteamGame* displayed{};
    Text current;
    Preferences choices;
    bool turnOn{}, accepted{};

    Text included(const SteamGame& game) const {
        for (const auto& file:choices.included) if (member(game,file)) return file;
        return {};
    }
    bool checked(const SteamGame& game) const {
        if (!choices.all) return !included(game).empty();
        if ((game.launcher==L"Manual" || game.exePath.empty()) && included(game).empty()) return false;
        return std::none_of(choices.excluded.begin(),choices.excluded.end(),
            [&](const Text& file){return belongs(game,file);});
    }
    size_t count() const {
        return size_t(std::count_if(catalog.begin(),catalog.end(),[&](const SteamGame& g){return checked(g);}));
    }
    void refresh() {
        EnableWindow(accept,count()>0);
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }
    // Keep filters and mode changes separate from path edits. All games uses
    // implicit defaults. Only manual entries and overrides need explicit paths.
    void chooseFile(SteamGame& game,const Text& file) {
        const bool remember=!choices.all || game.launcher==L"Manual" || !same(file,game.exePath) ||
            same(included(game),game.exePath);
        removeTitle(choices.included,game);
        if (remember) choices.included.push_back(file);
        if (choices.all) removeTitle(choices.excluded,game);
    }
    void toggle() {
        auto* game=selected();
        if (!game || game->candidates.empty()) return;
        if (checked(*game)) {
            if (choices.all) choices.excluded.push_back(game->candidates.front());
            else removeTitle(choices.included,*game);
        } else if (choices.all && !included(*game).empty()) {
            removeTitle(choices.excluded,*game);
        } else {
            const auto idx=size_t(SendMessageW(exe,CB_GETCURSEL,0,0));
            chooseFile(*game,game->candidates[idx<game->candidates.size() ? idx : 0]);
        }
        refresh();
    }
    static LRESULT CALLBACK listProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
        auto& self=*reinterpret_cast<Picker*>(data);
        if (msg==WM_NCDESTROY) RemoveWindowSubclass(h,listProc,id);
        if (msg==WM_KEYDOWN && wp==VK_SPACE) {
            if (!(lp & (1L<<30))) { self.alternatives(); self.toggle(); }
            return 0;
        }
        if (msg==WM_CHAR && wp==VK_SPACE) return 0;
        if (msg==WM_LBUTTONDOWN) {
            const auto item=SendMessageW(h,LB_ITEMFROMPOINT,0,lp);
            RECT r{};
            if (!HIWORD(item) && LOWORD(item)<self.visible.size() &&
                SendMessageW(h,LB_GETITEMRECT,LOWORD(item),LPARAM(&r))!=LB_ERR &&
                PtInRect(&r,POINT{short(LOWORD(lp)),short(HIWORD(lp))})) {
                SetFocus(h);
                SendMessageW(h,LB_SETCURSEL,LOWORD(item),0);
                self.alternatives();
                self.toggle();
                return 0;
            }
        }
        return DefSubclassProc(h,msg,wp,lp);
    }

    SteamGame* selected() {
        const auto row = size_t(SendMessageW(list, LB_GETCURSEL, 0, 0));
        return row < visible.size() ? &catalog[visible[row]] : nullptr;
    }

    void layout(bool place) {
        auto& t = theme;
        t.init(window, Modern::fit(owner, Width, Height));
        if (place) Modern::place(window, owner, t.px(Width), t.px(Height));
        t.style(window);
        t.move(window, SelectedMode, 20, 54, 216, 35);
        t.move(window, AllMode, 244, 54, 216, 35);
        t.move(window, Search, 56, 135, 390, 23);
        t.move(window, Games, 24, 183, 432, 252, !visible.empty());
        SendMessageW(list, LB_SETITEMHEIGHT, 0, t.px(42));
        t.move(window, Executable, 20, 477, 440, 230);
        SendMessageW(exe, CB_SETITEMHEIGHT, 0, t.px(29));
        SendMessageW(exe, CB_SETITEMHEIGHT, WPARAM(-1), t.px(29));
        t.move(window, Browse, 20, 559, 112, 36);
        t.move(window, IDCANCEL, 226, 559, 106, 36);
        t.move(window, IDOK, 342, 559, 118, 36);
    }

    // Keep an explicitly chosen binary selected even if a different binary
    // now ranks first, or the limited folder scan did not see the current one.
    void alternatives() {
        auto* game = selected();
        // A second click or a refined search can leave the same row selected.
        // Preserve the user's explicit alternative in that case.
        if (game == displayed && SendMessageW(exe, CB_GETCOUNT, 0, 0) > 0) return;
        displayed = game;
        SendMessageW(exe, CB_RESETCONTENT, 0, 0);
        int active = 0;
        if (game) {
            const auto preferred=included(*game);
            for (const auto& file : game->candidates) {
                const auto index = SendMessageW(exe, CB_ADDSTRING, 0, LPARAM(file.c_str()));
                if (index >= 0 && same(file, preferred)) active = int(index);
            }
        }
        const bool available = SendMessageW(exe, CB_GETCOUNT, 0, 0) > 0;
        if (!available) SendMessageW(exe, CB_ADDSTRING, 0, LPARAM(game ?
            L"Browse for the game executable…" : L"No game selected"));
        SendMessageW(exe, CB_SETCURSEL, active, 0);
        EnableWindow(exe, available && SendMessageW(exe, CB_GETCOUNT, 0, 0) > 1);
        InvalidateRect(exe, nullptr, TRUE);
    }

    void filter() {
        wchar_t value[161]{};
        GetWindowTextW(search, value, _countof(value));
        Text query(value);
        auto* previous = selected();
        int active = 0;
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        visible.clear();
        for (size_t i = 0; i < catalog.size(); ++i) {
            const auto& game = catalog[i];
            if (!contains(game.displayName, query) && !contains(game.launcher, query)) continue;
            const auto label = game.displayName + L" · " + game.launcher;
            const auto row = SendMessageW(list, LB_ADDSTRING, 0, LPARAM(label.c_str()));
            if (row < 0) continue;
            if (&game == previous || (!previous && member(game,current))) active = int(row);
            visible.push_back(i);
        }
        if (!visible.empty()) SendMessageW(list, LB_SETCURSEL, active, 0);
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        ShowWindow(list, visible.empty() ? SW_HIDE : SW_SHOWNA);
        alternatives();
        refresh();
    }

    size_t attach(const Text& path) {
        size_t match=catalog.size();
        for (size_t i=0;i<catalog.size();++i) {
            const auto& g=catalog[i];
            if (member(g,path)) return i;
            if (g.launcher!=L"Manual" && inside(path,g.installDir) &&
                (match==catalog.size() || g.installDir.size()>catalog[match].installDir.size())) match=i;
        }
        if (match==catalog.size()) {
            SteamGame game;
            const std::filesystem::path file(path);
            game.name=game.displayName=file.stem().wstring();
            game.installDir=file.parent_path().wstring();
            game.launcher=L"Manual";
            catalog.push_back(std::move(game));
        }
        catalog[match].candidates.push_back(path);
        return match;
    }

    bool create() {
        auto child = [&](int id, const wchar_t* type, DWORD style) {
            return CreateWindowExW(0, type, L"", WS_CHILD | WS_TABSTOP | style, 0, 0, 1, 1,
                window, HMENU(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
        };
        if (!Modern::button(window,SelectedMode,L"Selected games") ||
            !Modern::button(window,AllMode,L"All games")) return false;
        search = child(Search, L"EDIT", ES_AUTOHSCROLL);
        list = child(Games, L"LISTBOX", LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS |
            LBS_NOINTEGRALHEIGHT | WS_VSCROLL);
        exe = child(Executable, L"COMBOBOX", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED |
            CBS_HASSTRINGS | WS_VSCROLL);
        if (!search || !list || !exe || !Modern::button(window, Browse, L"Browse…") ||
            !Modern::button(window, IDCANCEL, L"Cancel")) return false;
        accept = Modern::button(window, IDOK, turnOn ? L"Enable" : L"Save");
        if (!accept || !SetWindowSubclass(list,listProc,2,DWORD_PTR(this))) return false;
        SendMessageW(search, EM_SETLIMITTEXT, 160, 0);
        SendMessageW(search, EM_SETCUEBANNER, TRUE, LPARAM(L"Search by game or launcher"));
        for (auto& game : catalog) {
            auto& files=game.candidates;
            files.erase(std::remove_if(files.begin(),files.end(),[](const Text& x){return !usable(x);}),files.end());
            if (!member(game,game.exePath)) game.exePath.clear();
        }
        for (const auto& file:choices.included) if (usable(file)) attach(file);
        for (const auto& file:choices.excluded) if (usable(file)) attach(file);
        layout(true);
        filter();
        return true;
    }

    void draw(const DRAWITEMSTRUCT& d) {
        const auto& t = theme;
        if (d.CtlType == ODT_BUTTON) {
            Modern::drawButton(d, t, d.CtlID == IDOK || d.CtlID == UINT(choices.all ? AllMode : SelectedMode), t.bg);
            return;
        }
        RECT r = d.rcItem;
        const bool chosen = (d.itemState & ODS_SELECTED) && !(d.itemState & ODS_COMBOBOXEDIT);
        const bool contrast = t.high && chosen;
        const auto fg = contrast ? t.onAccent : t.fg;
        Modern::fill(d.hDC, r, contrast ? t.accent : chosen ? t.hover : t.surface);
        if (d.CtlID == Games && d.itemID < visible.size()) {
            const auto& game = catalog[visible[d.itemID]];
            if (chosen && !t.high) Modern::fill(d.hDC, Modern::rect(r.left, r.top + t.px(8),
                t.px(3), Modern::height(r) - t.px(16)), t.accent);
            const bool mark=checked(game);
            const auto tick=Modern::rect(r.left+t.px(10),r.top+(Modern::height(r)-t.px(18))/2,t.px(18),t.px(18));
            const auto c=contrast ? t.onAccent : t.buttonFill;
            Modern::round(d.hDC,tick,t.px(4),mark ? c : t.surface,mark ? (contrast ? c : t.buttonEdge) : t.dim);
            if (mark) {
                Gdiplus::Graphics g(d.hDC);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                Gdiplus::Pen pen(Modern::color(Modern::buttonInk(c)),2.f*t.scale/96.f);
                auto x=int(tick.left),y=int(tick.top);
                g.DrawLine(&pen,x+t.px(4),y+t.px(9),x+t.px(8),y+t.px(13));
                g.DrawLine(&pen,x+t.px(8),y+t.px(13),x+t.px(14),y+t.px(5));
            }
            r.left += t.px(38);
            r.right -= t.px(12);
            RECT source = r;
            source.left = source.right - t.px(102);
            Modern::text(d.hDC, t.small, game.candidates.empty()?L"Needs .exe":game.launcher,
                source, contrast ? fg : t.dim, DT_RIGHT);
            r.right = source.left - t.px(4);
            if (member(game,current)) {
                RECT tag = r;
                tag.left = tag.right - t.px(55);
                Modern::text(d.hDC, t.small, L"Current", tag, t.high ? fg : t.accent, DT_CENTER);
                r.right = tag.left - t.px(4);
            }
            Modern::text(d.hDC, chosen ? t.bold : t.body, game.displayName, r, fg);
        } else if (d.CtlID == Executable && d.itemID != UINT(-1)) {
            const auto length = SendMessageW(exe, CB_GETLBTEXTLEN, d.itemID, 0);
            if (length >= 0 && length <= 32768) {
                Text label(size_t(length) + 1, L'\0');
                SendMessageW(exe, CB_GETLBTEXT, d.itemID, LPARAM(label.data()));
                label.resize(size_t(length));
                if (const auto* game = selected(); game && inside(label, game->installDir))
                    label.erase(0, game->installDir.size() + 1);
                InflateRect(&r, -t.px(7), 0);
                Modern::text(d.hDC, t.body, label, r, fg, DT_PATH_ELLIPSIS);
            }
        }
        Modern::focus(d);
    }

    void paint(HDC dc) const {
        const auto& t = theme;
        RECT r{};
        GetClientRect(window, &r);
        Modern::fill(dc, r, t.bg);
        Modern::text(dc, t.heading, L"Choose games", t.box(20, 10, 290, 36), t.fg);
        const Text total=std::to_wstring(count())+L" of "+std::to_wstring(catalog.size())+L" selected";
        Modern::text(dc,t.small,total,t.box(264,14,196,30),t.dim,DT_RIGHT);
        Modern::text(dc,t.small,choices.all ? L"New games are included automatically. Uncheck a game to exclude it." :
            L"Only checked games are included. Click a game or press Space to toggle it.",
            t.box(20,92,440,28),t.dim);
        Modern::round(dc, t.box(20, 126, 440, 40), t.px(6), t.surface,
            GetFocus() == search ? t.accent : t.edge);
        {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::Pen pen(Modern::color(t.dim), 1.5f * t.scale / 96.f);
            g.DrawEllipse(&pen, t.px(33), t.px(139), t.px(11), t.px(11));
            g.DrawLine(&pen, t.px(42), t.px(148), t.px(47), t.px(153));
        }
        Modern::round(dc, t.box(20, 179, 440, 260), t.px(7), t.surface, t.edge);
        if (visible.empty()) {
            Modern::text(dc, t.bold, catalog.empty() ? L"No installed games found" : L"No matching games",
                t.box(28, 278, 424, 28), t.fg, DT_CENTER);
            Modern::text(dc, t.body, L"Use Browse to choose a game executable.",
                t.box(28, 306, 424, 28), t.dim, DT_CENTER);
        }
        Modern::text(dc, t.bold, L"Game executable", t.box(20, 448, 440, 24), t.fg);
        Modern::text(dc, t.small, L"Browse to add a game. Selecting games won’t launch them.", t.box(20, 516, 440, 22), t.dim);
    }

    void confirm() {
        if (!count()) return;
        for (const auto& game:catalog) if (checked(game)) {
            auto file=included(game);
            if (!usable(file.empty()?game.exePath:file)) {
                MessageBoxW(window,L"A selected file is no longer available. Review your selection.",
                    L"Game unavailable",MB_ICONWARNING);
                return;
            }
        }
        accepted = true;
        DestroyWindow(window);
    }

    void browse() {
        wchar_t file[2048]{};
        const auto* game = selected();
        OPENFILENAMEW dialog{sizeof(dialog)};
        dialog.hwndOwner = window;
        dialog.lpstrTitle = L"Choose a game executable";
        dialog.lpstrInitialDir = game ? game->installDir.c_str() : nullptr;
        dialog.lpstrFilter = L"Game executables (*.exe)\0*.exe\0";
        dialog.lpstrFile = file;
        dialog.nMaxFile = _countof(file);
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
            OFN_HIDEREADONLY | OFN_DONTADDTORECENT;
        if (!GetOpenFileNameW(&dialog) || !window) return;
        std::error_code ec;
        auto path=std::filesystem::canonical(file,ec).wstring();
        if (ec || !usable(path)) {
            MessageBoxW(window,L"Choose the local executable that runs the game itself.",
                L"Unsupported executable",MB_ICONWARNING);
            return;
        }
        displayed=nullptr;
        const auto index=attach(path);
        chooseFile(catalog[index],path);
        SetWindowTextW(search,L"");
        filter();
        auto row=std::find(visible.begin(),visible.end(),index);
        if (row!=visible.end()) SendMessageW(list,LB_SETCURSEL,WPARAM(row-visible.begin()),0);
        alternatives();
        SetFocus(list);
    }
};

inline LRESULT CALLBACK procedure(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto* p = reinterpret_cast<Picker*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        p = static_cast<Picker*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        p->window = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(p));
    }
    if (!p) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_CREATE: return p->create() ? 0 : -1;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_NCDESTROY:
        p->window = nullptr;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        // A synchronous close can arrive inside GetMessage before it dequeues
        // anything. Wake the modal loop without issuing a second quit request.
        if (IsWindow(p->owner)) PostMessageW(p->owner, WM_NULL, 0, 0);
        break;
    case WM_COMMAND:
        if (!p->accept) break;
        switch (LOWORD(wp)) {
        case IDOK: p->confirm(); break;
        case IDCANCEL: DestroyWindow(h); break;
        case Browse: p->browse(); break;
        case SelectedMode: case AllMode:
            p->choices.all=LOWORD(wp)==AllMode;
            p->displayed=nullptr;
            p->alternatives();
            p->refresh();
            break;
        case Executable:
            if (HIWORD(wp)==CBN_SELCHANGE) {
                auto* game=p->selected();
                const auto i=size_t(SendMessageW(p->exe,CB_GETCURSEL,0,0));
                if (game && i<game->candidates.size()) {
                    p->chooseFile(*game,game->candidates[i]);
                    p->refresh();
                }
            }
            break;
        case Search:
            if (HIWORD(wp) == EN_CHANGE) p->filter();
            if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) InvalidateRect(h, nullptr, FALSE);
            break;
        case Games:
            if (HIWORD(wp) == LBN_SELCHANGE || HIWORD(wp) == LBN_DBLCLK) p->alternatives();
            break;
        }
        return 0;
    case WM_MEASUREITEM:
        reinterpret_cast<MEASUREITEMSTRUCT*>(lp)->itemHeight = p->theme.px(42);
        return TRUE;
    case WM_DRAWITEM: p->draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)); return TRUE;
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORSTATIC:
        SetTextColor(HDC(wp), p->theme.fg);
        SetBkColor(HDC(wp), p->theme.surface);
        return LRESULT(p->theme.card);
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(h, &ps);
        p->paint(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SETTINGCHANGE: case WM_THEMECHANGED: case WM_DWMCOLORIZATIONCOLORCHANGED:
        if (p->accept) p->layout(false);
        return 0;
    case WM_DPICHANGED:
        if (p->accept) p->layout(true);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
}

inline bool pick(HWND owner, const std::wstring& current, bool turnOn, Preferences& choices) {
    using namespace Detail;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = ClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    Picker state;
    state.owner = owner;
    state.current = current;
    state.choices = choices;
    state.turnOn = turnOn;
    // Manual selection remains available when a launcher cannot be queried.
    try { state.catalog = DetectInstalledGames(); } catch (...) { state.catalog.clear(); }
    HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, ClassName,
        turnOn ? L"Enable gaming mode" : L"Choose games",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, 0, 0, 1, 1,
        owner, nullptr, wc.hInstance, &state);
    if (!h) return false;
    const bool enable = IsWindowEnabled(owner) != FALSE;
    if (enable) EnableWindow(owner, FALSE);
    ShowWindow(h, SW_SHOW);
    SetFocus(state.search);
    MSG msg{};
    // Keep dispatching the widget's timers and shutdown messages while modal.
    while (state.window) {
        const int status = GetMessageW(&msg, nullptr, 0, 0);
        if (status <= 0) {
            if (!status) PostQuitMessage(int(msg.wParam));
            if (state.window) DestroyWindow(h);
            break;
        }
        if (!state.window) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            break;
        }
        if (msg.message == WM_KEYDOWN && (msg.hwnd == h || IsChild(h, msg.hwnd))) {
            if ((msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE) &&
                SendMessageW(state.exe, CB_GETDROPPEDSTATE, 0, 0)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                continue;
            }
            if (msg.wParam == VK_ESCAPE) { DestroyWindow(h); continue; }
            if (msg.wParam == VK_TAB) {
                if (auto next = GetNextDlgTabItem(h, msg.hwnd, GetKeyState(VK_SHIFT) < 0))
                    SetFocus(next);
                continue;
            }
            if (msg.wParam == 'F' && GetKeyState(VK_CONTROL) < 0) {
                SetFocus(state.search);
                SendMessageW(state.search, EM_SETSEL, 0, -1);
                continue;
            }
            if (msg.wParam == VK_RETURN) {
                const int id = GetDlgCtrlID(msg.hwnd);
                if (id == Browse || id == IDCANCEL || id==SelectedMode || id==AllMode)
                    SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
                else state.confirm();
                continue;
            }
            if (msg.hwnd == state.search && msg.wParam == VK_DOWN && !state.visible.empty()) {
                SetFocus(state.list);
                continue;
            }
        }
        if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (enable && IsWindow(owner)) { EnableWindow(owner, TRUE); SetActiveWindow(owner); }
    if (state.accepted) choices = std::move(state.choices);
    return state.accepted;
}
}
