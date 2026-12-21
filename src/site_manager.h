#pragma once
#include "ui_settings.h"
#include <winhttp.h>
#include <vector>
#include <algorithm>

namespace shelf::sites {
struct Site { std::wstring name,url; };
constexpr int maxCustom=32;
inline std::wstring trim(std::wstring s) {
    auto a=s.find_first_not_of(L" \t\r\n"); if(a==s.npos) return {};
    return s.substr(a,s.find_last_not_of(L" \t\r\n")-a+1);
}
inline std::wstring configPath() {
    wchar_t p[32768]{}; DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",p,32768);
    if(!n || n>=32768) return {};
    std::wstring dir=std::wstring(p)+L"\\LoopShelf"; CreateDirectoryW(dir.c_str(),nullptr);
    return dir+L"\\sites.ini";
}
inline bool normalizeUrl(std::wstring& url,std::wstring* host=nullptr) {
    url=trim(url);
    if(url.empty() || url.size()>2048) return false;
    for(wchar_t c:url) if(c<=32 || c==L'\\') return false;
    if(url.find(L"://")==url.npos) url=L"https://"+url;
    URL_COMPONENTS parts{}; parts.dwStructSize=sizeof(parts);
    parts.dwSchemeLength=DWORD(-1); parts.dwHostNameLength=DWORD(-1);
    parts.dwUserNameLength=DWORD(-1); parts.dwPasswordLength=DWORD(-1);
    if(!WinHttpCrackUrl(url.c_str(),static_cast<DWORD>(url.size()),0,&parts)) return false;
    if((parts.nScheme!=INTERNET_SCHEME_HTTPS && parts.nScheme!=INTERNET_SCHEME_HTTP) ||
       !parts.dwHostNameLength || parts.dwUserNameLength || parts.dwPasswordLength) return false;
    if(host) host->assign(parts.lpszHostName,parts.dwHostNameLength);
    return true;
}
inline std::vector<Site> load() {
    std::vector<Site> out; auto p=configPath(); if(p.empty()) return out;
    int count=GetPrivateProfileIntW(L"Sites",L"Count",0,p.c_str());
    for(int i=0;i<std::clamp(count,0,maxCustom);++i) {
        auto section=L"Site"+std::to_wstring(i); wchar_t name[64]{},url[4096]{};
        GetPrivateProfileStringW(section.c_str(),L"Name",L"",name,64,p.c_str());
        GetPrivateProfileStringW(section.c_str(),L"Url",L"",url,4096,p.c_str());
        Site s{trim(name),url};
        if(!s.name.empty() && normalizeUrl(s.url)) out.push_back(std::move(s));
    }
    return out;
}
inline bool save(const std::vector<Site>& entries) {
    auto p=configPath(); if(p.empty()) return false;
    auto dir=p.substr(0,p.find_last_of(L"\\/")); wchar_t temp[MAX_PATH]{};
    if(!GetTempFileNameW(dir.c_str(),L"lsh",0,temp)) return false;
    HANDLE f=CreateFileW(temp,GENERIC_WRITE,FILE_SHARE_READ,nullptr,TRUNCATE_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE) { DeleteFileW(temp); return false; }
    const WORD bom=0xfeff; DWORD written=0;
    bool ok=WriteFile(f,&bom,sizeof(bom),&written,nullptr) && written==sizeof(bom);
    CloseHandle(f);
    for(size_t i=0;i<entries.size();++i) {
        auto section=L"Site"+std::to_wstring(i);
        if(!ok || !WritePrivateProfileStringW(section.c_str(),L"Name",entries[i].name.c_str(),temp) ||
           !WritePrivateProfileStringW(section.c_str(),L"Url",entries[i].url.c_str(),temp)) { ok=false; break; }
    }
    auto count=std::to_wstring(entries.size());
    if(ok) ok=WritePrivateProfileStringW(L"Sites",L"Count",count.c_str(),temp)!=FALSE;
    WritePrivateProfileStringW(nullptr,nullptr,nullptr,temp);
    if(ok) ok=MoveFileExW(temp,p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
    if(!ok) DeleteFileW(temp);
    return ok;
}

class Manager {
    HWND window=nullptr,list=nullptr,name=nullptr,url=nullptr;
    HINSTANCE instance=nullptr;
    HFONT font=nullptr;
    HBRUSH bgBrush=nullptr,fieldBrush=nullptr;
    std::vector<Site> entries;
    bool accepted=false,done=false;
    static constexpr wchar_t cls[]=L"LoopShelfSiteManager";
    enum { Name=701,Url,List,Add,Remove,Save,Cancel };
    static const wchar_t* tr(const wchar_t* en,const wchar_t* ru) { return settings::tr(en,ru); }
    HWND child(const wchar_t* type,const wchar_t* label,DWORD style,int id,int x,int y,int w,int h) {
        HWND c=CreateWindowExW(wcscmp(type,L"EDIT")==0?WS_EX_CLIENTEDGE:0,type,label,WS_CHILD|WS_VISIBLE|style,
            x,y,w,h,window,reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),instance,nullptr);
        if(c) SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
        return c;
    }
    static std::wstring value(HWND h) {
        int n=GetWindowTextLengthW(h); std::wstring s(n+1,L'\0');
        GetWindowTextW(h,&s[0],n+1); s.resize(n); return trim(s);
    }
    void refresh() {
        SendMessageW(list,LB_RESETCONTENT,0,0);
        for(auto& e:entries) SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>((e.name+L"   ·   "+e.url).c_str()));
        EnableWindow(GetDlgItem(window,Remove),FALSE);
    }
    bool add() {
        Site s{value(name),value(url)}; std::wstring host;
        if(!normalizeUrl(s.url,&host)) {
            MessageBoxW(window,tr(L"Enter a valid HTTP or HTTPS address.",L"Введите корректный адрес HTTP или HTTPS."),L"LoopShelf",MB_OK|MB_ICONWARNING); return false;
        }
        if(s.name.empty()) s.name=host;
        if(s.name.size()>32) s.name.resize(32);
        if(entries.size()>=maxCustom) {
            MessageBoxW(window,tr(L"The site list is full.",L"Список сайтов заполнен."),L"LoopShelf",MB_OK|MB_ICONINFORMATION); return false;
        }
        for(auto& e:entries) if(e.url==s.url) {
            MessageBoxW(window,tr(L"This address is already in the list.",L"Этот адрес уже есть в списке."),L"LoopShelf",MB_OK|MB_ICONINFORMATION); return false;
        }
        entries.push_back(std::move(s)); refresh(); SetWindowTextW(name,L""); SetWindowTextW(url,L""); SetFocus(name); return true;
    }
    void remove() {
        int i=static_cast<int>(SendMessageW(list,LB_GETCURSEL,0,0));
        if(i>=0 && static_cast<size_t>(i)<entries.size()) { entries.erase(entries.begin()+i); refresh(); }
    }
    void init() {
        font=CreateFontW(-15,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        bgBrush=CreateSolidBrush(theme::bg); fieldBrush=CreateSolidBrush(theme::field);
        child(L"STATIC",tr(L"Site name",L"Название сайта"),SS_LEFT,710,16,15,150,22);
        name=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Name,16,39,180,28);
        SendMessageW(name,EM_SETLIMITTEXT,32,0);
        child(L"STATIC",L"URL",SS_LEFT,711,208,15,300,22);
        url=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Url,208,39,320,28);
        SendMessageW(url,EM_SETLIMITTEXT,2048,0);
        child(L"BUTTON",tr(L"Add",L"Добавить"),WS_TABSTOP|BS_OWNERDRAW,Add,16,76,108,30);
        child(L"STATIC",tr(L"Your sites",L"Ваши сайты"),SS_LEFT,712,16,116,200,22);
        list=child(L"LISTBOX",L"",WS_TABSTOP|WS_VSCROLL|WS_HSCROLL|WS_BORDER|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,List,16,140,512,130);
        SendMessageW(list,LB_SETHORIZONTALEXTENT,1400,0);
        child(L"BUTTON",tr(L"Remove",L"Удалить"),WS_TABSTOP|BS_OWNERDRAW,Remove,16,280,108,30);
        child(L"BUTTON",tr(L"Save",L"Сохранить"),WS_TABSTOP|BS_OWNERDRAW,Save,300,326,108,32);
        child(L"BUTTON",tr(L"Cancel",L"Отмена"),WS_TABSTOP|BS_OWNERDRAW,Cancel,420,326,108,32);
        refresh(); SetFocus(name);
    }
    static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l) {
        auto* self=reinterpret_cast<Manager*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(m==WM_NCCREATE) {
            self=static_cast<Manager*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->window=h; SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(!self) return DefWindowProcW(h,m,w,l);
        if(m==WM_CREATE) { self->init(); return 0; }
        if(m==WM_ERASEBKGND) { RECT r{}; GetClientRect(h,&r); theme::fill(reinterpret_cast<HDC>(w),r,theme::bg); return 1; }
        if(m==WM_CTLCOLORSTATIC || m==WM_CTLCOLOREDIT || m==WM_CTLCOLORLISTBOX) {
            HDC dc=reinterpret_cast<HDC>(w); bool field=m!=WM_CTLCOLORSTATIC;
            SetTextColor(dc,theme::text); SetBkColor(dc,field?theme::field:theme::bg);
            return reinterpret_cast<LRESULT>(field?self->fieldBrush:self->bgBrush);
        }
        if(m==WM_DRAWITEM) {
            auto* d=reinterpret_cast<DRAWITEMSTRUCT*>(l);
            if(d) theme::button(*d,d->CtlID==Add || d->CtlID==Save);
            return TRUE;
        }
        if(m==WM_COMMAND) {
            switch(LOWORD(w)) {
                case Add: self->add(); return 0;
                case Remove: self->remove(); return 0;
                case List: if(HIWORD(w)==LBN_SELCHANGE) EnableWindow(GetDlgItem(h,Remove),TRUE); return 0;
                case Save: 
                    if((!value(self->name).empty() || !value(self->url).empty()) && !self->add()) return 0;
                    self->accepted=true; self->done=true; DestroyWindow(h); return 0;
                case Cancel: case IDCANCEL: self->done=true; DestroyWindow(h); return 0;
                case IDOK: if(GetFocus()==self->name || GetFocus()==self->url) self->add(); return 0;
            }
        }
        if(m==WM_CLOSE) { self->done=true; DestroyWindow(h); return 0; }
        if(m==WM_NCDESTROY) { self->window=nullptr; self->done=true; }
        return DefWindowProcW(h,m,w,l);
    }
public:
    bool run(HWND owner,HINSTANCE module,std::vector<Site>& sites) {
        entries=sites; instance=module;
        WNDCLASSEXW wc{}; wc.cbSize=sizeof(wc); wc.lpfnWndProc=proc; wc.hInstance=instance;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hbrBackground=nullptr; wc.lpszClassName=cls;
        if(!RegisterClassExW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
        RECT parent{}; GetWindowRect(owner,&parent);
        RECT size{0,0,544,372}; AdjustWindowRectEx(&size,WS_POPUP|WS_CAPTION|WS_SYSMENU,FALSE,WS_EX_DLGMODALFRAME);
        int width=size.right-size.left,height=size.bottom-size.top;
        HWND root=GetAncestor(owner,GA_ROOT); if(!root) root=owner;
        window=CreateWindowExW(WS_EX_DLGMODALFRAME,cls,settings::tr(L"Manage sites",L"Управление сайтами"),
            WS_POPUP|WS_CAPTION|WS_SYSMENU,(parent.left+parent.right-width)/2,(parent.top+parent.bottom-height)/2,
            width,height,root,nullptr,instance,this);
        if(!window) return false;
        bool wasEnabled=IsWindowEnabled(root)!=FALSE;
        if(wasEnabled) EnableWindow(root,FALSE);
        ShowWindow(window,SW_SHOW); UpdateWindow(window);
        MSG msg{}; bool quit=false;
        while(!done) {
            int result=GetMessageW(&msg,nullptr,0,0);
            if(result<=0) { quit=result==0; if(window) DestroyWindow(window); break; }
            if(!IsDialogMessageW(window,&msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        if(wasEnabled) EnableWindow(root,TRUE);
        SetForegroundWindow(root);
        if(font) { DeleteObject(font); font=nullptr; }
        if(bgBrush) { DeleteObject(bgBrush); bgBrush=nullptr; }
        if(fieldBrush) { DeleteObject(fieldBrush); fieldBrush=nullptr; }
        UnregisterClassW(cls,instance);
        if(quit) PostQuitMessage(static_cast<int>(msg.wParam));
        if(accepted) sites=std::move(entries);
        return accepted;
    }
};
}
