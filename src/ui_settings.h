#pragma once
#include "ui_theme.h"
#include <commdlg.h>
#include <atomic>
#include <mutex>
#include <set>
#include <string>

namespace shelf::settings {
inline std::atomic<bool> russian{false};
inline std::atomic<int> colour{0};
inline std::atomic<COLORREF> customColour{RGB(111,213,187)};
constexpr UINT changedMessage=WM_APP+42;
inline std::mutex windowsMutex;
inline std::set<HWND> windows;
inline const wchar_t* tr(const wchar_t* en,const wchar_t* ru) { return russian.load()?ru:en; }
inline std::wstring file() {
    wchar_t root[32768]{}; DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",root,32768);
    if(!n || n>=32768) return {};
    std::wstring dir=std::wstring(root)+L"\\LoopShelf";
    CreateDirectoryW(dir.c_str(),nullptr);
    return dir+L"\\interface.ini";
}
inline void load() {
    static std::once_flag once;
    std::call_once(once,[] {
        auto p=file();
        if(!p.empty()) {
            russian=GetPrivateProfileIntW(L"Interface",L"Russian",0,p.c_str())!=0;
            int c=GetPrivateProfileIntW(L"Interface",L"Colour",0,p.c_str());
            colour=(c>=0 && c<=4)?c:0;
            customColour=static_cast<COLORREF>(GetPrivateProfileIntW(L"Interface",L"CustomColour",RGB(111,213,187),p.c_str()))&0xffffff;
        }
        theme::palette(colour.load(),customColour.load());
    });
}
inline void attach(HWND h) { std::lock_guard<std::mutex> lock(windowsMutex); windows.insert(h); }
inline void detach(HWND h) { std::lock_guard<std::mutex> lock(windowsMutex); windows.erase(h); }
inline void update(bool ru,int c) {
    russian=ru; colour=(c>=0 && c<=4)?c:0; theme::palette(colour.load(),customColour.load());
    auto p=file();
    if(!p.empty()) {
        WritePrivateProfileStringW(L"Interface",L"Russian",ru?L"1":L"0",p.c_str());
        auto value=std::to_wstring(colour.load());
        WritePrivateProfileStringW(L"Interface",L"Colour",value.c_str(),p.c_str());
        auto custom=std::to_wstring(customColour.load());
        WritePrivateProfileStringW(L"Interface",L"CustomColour",custom.c_str(),p.c_str());
    }
    std::lock_guard<std::mutex> lock(windowsMutex);
    for(HWND h:windows) PostMessageW(h,changedMessage,0,0);
}
inline void menu(HWND owner,HWND anchor) {
    HMENU root=CreatePopupMenu(), lang=CreatePopupMenu(), colors=CreatePopupMenu();
    if(!root || !lang || !colors) {
        if(root) DestroyMenu(root);
        if(lang) DestroyMenu(lang);
        if(colors) DestroyMenu(colors);
        return;
    }
    AppendMenuW(lang,MF_STRING|(russian.load()?0:MF_CHECKED),401,L"English");
    AppendMenuW(lang,MF_STRING|(russian.load()?MF_CHECKED:0),402,L"Русский");
    const wchar_t* names[]={tr(L"Mint",L"Мята"),tr(L"Violet",L"Фиолетовый"),tr(L"Blue",L"Синий"),tr(L"Amber",L"Янтарный")};
    for(int i=0;i<4;++i) AppendMenuW(colors,MF_STRING|(colour.load()==i?MF_CHECKED:0),410+i,names[i]);
    AppendMenuW(colors,MF_STRING|(colour.load()==4?MF_CHECKED:0),414,tr(L"Custom colour...",L"Свой цвет..."));
    AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(lang),tr(L"Language",L"Язык"));
    AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(colors),tr(L"Interface colour",L"Цвет интерфейса"));
    RECT r{}; GetWindowRect(anchor,&r);
    int cmd=TrackPopupMenu(root,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_RIGHTALIGN|TPM_TOPALIGN,r.right,r.bottom,0,owner,nullptr);
    DestroyMenu(root);
    if(cmd==401 || cmd==402) update(cmd==402,colour.load());
    else if(cmd>=410 && cmd<414) update(russian.load(),cmd-410);
    else if(cmd==414) {
        static COLORREF swatches[16]{};
        CHOOSECOLORW choose{}; choose.lStructSize=sizeof(choose); choose.hwndOwner=owner;
        choose.rgbResult=customColour.load(); choose.lpCustColors=swatches; choose.Flags=CC_FULLOPEN|CC_RGBINIT;
        if(ChooseColorW(&choose)) { customColour=choose.rgbResult; update(russian.load(),4); }
    }
}
}
