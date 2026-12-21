#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/gui/iplugview.h"
using namespace Steinberg;
using namespace Steinberg::Vst;
static void pump(DWORD ms) {
    auto until=GetTickCount64()+ms; MSG msg{};
    while(GetTickCount64()<until) {
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(10);
    }
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=2) return 1;
    HMODULE mod=LoadLibraryW(argv[1]); if(!mod) return 2;
    using GetFactory=IPluginFactory* (PLUGIN_API*)();
    auto get=reinterpret_cast<GetFactory>(GetProcAddress(mod,"GetPluginFactory"));
    if(!get) return 3;
    auto* f=get(); PClassInfo ci{}; f->getClassInfo(0,&ci);
    IEditController* e=nullptr;
    if(f->createInstance(ci.cid,INLINE_UID_OF(IEditController),reinterpret_cast<void**>(&e))!=kResultOk || !e) return 4;
    auto* view=e->createView(ViewType::kEditor);
    HWND parent=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"Test",WS_POPUP,-20000,-20000,980,690,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!view || !parent || view->attached(parent,kPlatformTypeHWND)!=kResultOk) return 5;
    HWND editor=FindWindowExW(parent,nullptr,L"LoopShelfVstEditorWindow",nullptr);
    HWND panel=FindWindowExW(editor,nullptr,L"LoopShelfLibraryPanel",nullptr);
    if(!editor || !panel || !GetDlgItem(editor,113)) return 6;
    pump(1500);
    SendMessageW(editor,WM_COMMAND,MAKEWPARAM(113,BN_CLICKED),0); pump(2500);
    SendMessageW(editor,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0); pump(200);
    bool shown=(GetWindowLongPtrW(panel,GWL_STYLE)&WS_VISIBLE)!=0;
    SendMessageW(editor,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0); pump(200);
    bool hidden=(GetWindowLongPtrW(panel,GWL_STYLE)&WS_VISIBLE)==0;
    SendMessageW(editor,WM_COMMAND,MAKEWPARAM(113,BN_CLICKED),0); pump(200);
    wchar_t status[512]{}; GetWindowTextW(GetDlgItem(editor,112),status,512);
    std::printf("Tabs: library shown=%d hidden=%d, BandLab button=%d\n",shown,hidden,GetDlgItem(editor,113)!=nullptr);
    ::wprintf(L"Status: %ls\n",status);
    view->removed(); view->release(); DestroyWindow(parent); e->release(); f->release(); FreeLibrary(mod);
    return shown && hidden ? 0 : 7;
}
