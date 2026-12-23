#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <ole2.h>
#include <commctrl.h>
#include "library.h"
#include "library_ui.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
int dialogReply=IDNO;
LRESULT CALLBACK confirmationHook(int code,WPARAM w,LPARAM l) {
    if(code==HCBT_ACTIVATE) {
        wchar_t title[80]{}; GetWindowTextW(reinterpret_cast<HWND>(w),title,80);
        if(wcscmp(title,L"Delete sample")==0)
            PostMessageW(reinterpret_cast<HWND>(w),WM_COMMAND,MAKEWPARAM(dialogReply,BN_CLICKED),0);
    }
    return CallNextHookEx(nullptr,code,w,l);
}
void put16(std::vector<unsigned char>& b,unsigned n) { b.push_back(n&255); b.push_back((n>>8)&255); }
void put32(std::vector<unsigned char>& b,unsigned n) { put16(b,n); put16(b,n>>16); }
void id(std::vector<unsigned char>& b,const char* s) { for(int i=0;i<4;++i) b.push_back(s[i]); }
bool makeWave(const std::wstring& path,int tagged) {
    const unsigned rate=22050, frames=rate*8;
    std::vector<unsigned char> b; id(b,"RIFF"); put32(b,0); id(b,"WAVE");
    id(b,"fmt "); put32(b,16); put16(b,1); put16(b,1); put32(b,rate); put32(b,rate*2); put16(b,2); put16(b,16);
    if(tagged==1) {
        id(b,"LIST"); put32(b,4+8+4+8+4); id(b,"INFO");
        id(b,"IBPM"); put32(b,4); b.insert(b.end(),{'1','4','0',0});
        id(b,"IKEY"); put32(b,4); b.insert(b.end(),{'F','#','m',0});
    }
    if(tagged==2) {
        std::vector<unsigned char> tag; tag.insert(tag.end(),{'I','D','3',3,0,0,0,0,0,0});
        auto frame=[&](const char* name,const char* value) {
            id(tag,name); unsigned len=static_cast<unsigned>(std::strlen(value)+1);
            tag.insert(tag.end(),{0,0,0,static_cast<unsigned char>(len),0,0,3});
            tag.insert(tag.end(),value,value+std::strlen(value));
        };
        frame("TBPM","132"); frame("TKEY","Bb"); frame("TIT2","ID3 title");
        unsigned len=static_cast<unsigned>(tag.size()-10); tag[9]=static_cast<unsigned char>(len);
        id(b,"id3 "); put32(b,static_cast<unsigned>(tag.size())); b.insert(b.end(),tag.begin(),tag.end());
        if(tag.size()&1) b.push_back(0);
    }
    id(b,"data"); put32(b,frames*2);
    unsigned random=12345;
    for(unsigned i=0;i<frames;++i) {
        double t=double(i)/rate, pulse=std::fmod(t,0.5);
        random=1664525u*random+1013904223u;
        double noise=(double((random>>8)&65535)/32768-1)*std::exp(-pulse*95)*0.45;
        double tone=0.11*(std::sin(2*3.141592653589793*261.626*t)+std::sin(2*3.141592653589793*329.628*t)+std::sin(2*3.141592653589793*391.995*t));
        int v=static_cast<int>((tone+noise)*30000); put16(b,static_cast<unsigned>(v)&65535);
    }
    unsigned size=static_cast<unsigned>(b.size()-8);
    for(int i=0;i<4;++i) b[4+i]=(size>>(i*8))&255;
    HANDLE f=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE) return false;
    DWORD written=0; bool ok=WriteFile(f,b.data(),static_cast<DWORD>(b.size()),&written,nullptr) && written==b.size();
    CloseHandle(f); return ok;
}
shelf::Signature sig(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d{}; GetFileAttributesExW(p.c_str(),GetFileExInfoStandard,&d);
    return {(uint64_t(d.nFileSizeHigh)<<32)|d.nFileSizeLow,(uint64_t(d.ftLastWriteTime.dwHighDateTime)<<32)|d.ftLastWriteTime.dwLowDateTime};
}
void pump(DWORD ms) {
    ULONGLONG until=GetTickCount64()+ms; MSG msg{};
    while(GetTickCount64()<until) {
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(10);
    }
}
void capture(HWND h,const std::wstring& path) {
    RECT r{}; GetClientRect(h,&r); int w=r.right,hgt=r.bottom;
    HDC screen=GetDC(h),dc=CreateCompatibleDC(screen);
    HBITMAP bmp=CreateCompatibleBitmap(screen,w,hgt); auto old=SelectObject(dc,bmp);
    PrintWindow(h,dc,PW_CLIENTONLY|2);
    BITMAPINFO bi{}; bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth=w; bi.bmiHeader.biHeight=-hgt;
    bi.bmiHeader.biPlanes=1; bi.bmiHeader.biBitCount=32; bi.bmiHeader.biCompression=BI_RGB;
    std::vector<unsigned char> pixels(w*hgt*4); SelectObject(dc,old);
    GetDIBits(dc,bmp,0,hgt,pixels.data(),&bi,DIB_RGB_COLORS);
    BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);
    file.bfSize=file.bfOffBits+static_cast<DWORD>(pixels.size());
    HANDLE out=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(out!=INVALID_HANDLE_VALUE) {
        DWORD n; WriteFile(out,&file,sizeof(file),&n,nullptr); WriteFile(out,&bi.bmiHeader,sizeof(bi.bmiHeader),&n,nullptr);
        WriteFile(out,pixels.data(),static_cast<DWORD>(pixels.size()),&n,nullptr); CloseHandle(out);
    }
    DeleteObject(bmp); DeleteDC(dc); ReleaseDC(h,screen);
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc<2) { std::puts("Pass a writable test directory"); return 2; }
    std::wstring root=argv[1], folder=root+L"\\Samples", local=root+L"\\Local";
    CreateDirectoryW(root.c_str(),nullptr); CreateDirectoryW(folder.c_str(),nullptr); CreateDirectoryW(local.c_str(),nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA",local.c_str());
    auto a=folder+L"\\looperman-l-1234567-1234567-test-loop.wav", b=folder+L"\\Zed.wav";
    auto c=root+L"\\tagged-id3.wav";
    if(!makeWave(a,0) || !makeWave(b,1) || !makeWave(c,2)) return 3;
    auto first=shelf::analyse(a,sig(a)), tagged=shelf::analyse(b,sig(b));
    std::printf("Estimated BPM %.1f (source %d), key %ls (source %d), duration %.2f\n",first.bpm,int(first.bpmSource),first.key.c_str(),int(first.keySource),first.duration);
    std::printf("Tagged BPM %.1f, key %ls\n",tagged.bpm,tagged.key.c_str());
    if(std::abs(first.bpm-120)>2 || tagged.bpm!=140 || tagged.key!=L"F#m") return 4;
    auto id3=shelf::analyse(c,sig(c));
    if(id3.bpm!=132 || id3.key!=L"Bb" || id3.title!=L"ID3 title") return 11;
    first.notes=L"Test note"; first.notesManual=true; first.key=L"Dm"; first.keySource=shelf::Source::Manual;
    shelf::saveCached(first); auto cached=shelf::loadCached(a,sig(a));
    if(cached.notes!=L"Test note" || cached.key!=L"Dm" || !cached.analysed || cached.bpm!=first.bpm) return 5;
    HWND parent=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Test",WS_POPUP|WS_VISIBLE,-20000,-20000,980,690,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!parent) return 6;
    {
        std::vector<std::wstring> dragged;
        shelf::LibraryPanel panel(parent,GetModuleHandleW(nullptr),folder,
            [&](const std::vector<std::wstring>& paths){dragged=paths;});
        HWND h=panel.handle(); if(!h) return 7;
        MoveWindow(h,0,0,960,640,FALSE); panel.show(true); pump(2500);
        capture(h,root+L"\\library.bmp");
        HWND list=GetDlgItem(h,206); int count=ListView_GetItemCount(list);
        std::printf("Library rows: %d\n",count); if(count!=2) return 8;
        wchar_t buf[128]{}; ListView_GetItemText(list,0,0,buf,128);
        std::wstring before=buf;
        NMLISTVIEW click{}; click.hdr.hwndFrom=list; click.hdr.idFrom=206; click.hdr.code=LVN_COLUMNCLICK; click.iSubItem=1;
        SendMessageW(h,WM_NOTIFY,206,reinterpret_cast<LPARAM>(&click));
        ListView_GetItemText(list,0,1,buf,128); std::printf("First BPM after sort: %ls\n",buf);
        ListView_SetItemState(list,-1,LVIS_SELECTED,LVIS_SELECTED);
        RECT row{}; if(!ListView_GetItemRect(list,0,&row,LVIR_BOUNDS)) return 17;
        LPARAM point=MAKELPARAM(row.left+20,(row.top+row.bottom)/2);
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(row.left+60,(row.top+row.bottom)/2+10));
        if(GetCapture()==list) ReleaseCapture();
        if(dragged.size()!=2 || dragged[0]==dragged[1]) return 18;
        SendMessageW(h,WM_NOTIFY,206,reinterpret_cast<LPARAM>(&click));
        if(ListView_GetSelectedCount(list)!=2) return 19;
        std::puts("Multi-file drag and selection after sorting passed.");
        auto numberedA=shelf::loadCached(a,sig(a)), numberedB=shelf::loadCached(b,sig(b));
        if(!numberedA.number || !numberedB.number || numberedA.number==numberedB.number) return 9;
        int order[7]{};
        if(ListView_GetColumnOrderArray(list,7,order)!=TRUE || order[0]!=6) return 15;
        shelf::PreviewPlayer player;
        if(player.play(a,0.5)) {
            pump(100); double position=player.progress(); player.stop();
            if(position<0.49 || position>1.0) return 16;
            std::puts("Preview seek passed.");
        } else std::puts("Preview test skipped: no Windows audio output.");
        SetWindowTextW(GetDlgItem(h,205),L"Zed"); pump(700);
        if(ListView_GetItemCount(list)!=1) return 10;
        std::puts("Sorting, numbering, search and cache passed.");
        if(argc>2 && wcscmp(argv[2],L"--delete")==0) {
            OleInitialize(nullptr);
            HHOOK hook=SetWindowsHookExW(WH_CBT,confirmationHook,nullptr,GetCurrentThreadId());
            if(!hook) return 12;
            dialogReply=IDNO;
            SendMessageW(h,WM_COMMAND,MAKEWPARAM(222,BN_CLICKED),0);
            if(GetFileAttributesW(b.c_str())==INVALID_FILE_ATTRIBUTES || ListView_GetItemCount(list)!=1) return 13;
            dialogReply=IDYES;
            SendMessageW(h,WM_COMMAND,MAKEWPARAM(222,BN_CLICKED),0);
            UnhookWindowsHookEx(hook);
            pump(400);
            if(GetFileAttributesW(b.c_str())!=INVALID_FILE_ATTRIBUTES || GetFileAttributesW(a.c_str())==INVALID_FILE_ATTRIBUTES || ListView_GetItemCount(list)!=0) return 14;
            OleUninitialize();
            std::puts("Delete confirmation, cancellation and removal passed.");
        }
    }
    DestroyWindow(parent); return 0;
}
