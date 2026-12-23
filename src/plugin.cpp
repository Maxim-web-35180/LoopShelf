#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <mmsystem.h>
#include <ole2.h>
#include <WebView2.h>
#include "library_ui.h"
#include "ui_theme.h"
#include "ui_settings.h"
#include "site_manager.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/gui/iplugview.h"
#include <atomic>
#include <memory>
#include <functional>
#include <string>
#include <vector>
#include <algorithm>
#include <array>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
const TUID pluginId = INLINE_UID(0xB6CF0A91, 0xD51F4D22, 0xA6E48102, 0x4FCE739B);
bool same(const void* a, const void* b) { return a && b && std::memcmp(a,b,16)==0; }
HMODULE selfModule() {
    HMODULE m=nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&selfModule), &m);
    return m;
}
std::wstring moduleFolder() {
    wchar_t p[32768]{}; GetModuleFileNameW(selfModule(),p,32768);
    std::wstring s=p; auto n=s.find_last_of(L"\\/"); return n==s.npos ? L"" : s.substr(0,n);
}
std::wstring rootFolder() {
    wchar_t p[32768]{}; DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",p,32768);
    if (!n || n>=32768) return L"";
    std::wstring s=std::wstring(p)+L"\\LoopShelf"; CreateDirectoryW(s.c_str(),nullptr); return s;
}
std::wstring libraryFolder() {
    auto root=rootFolder(); if(root.empty()) return L"";
    auto s=root+L"\\Samples"; CreateDirectoryW(s.c_str(),nullptr); return s;
}
bool isWave(const std::wstring& s) {
    if(s.size()<4) return false;
    auto ext=s.substr(s.size()-4); return _wcsicmp(ext.c_str(),L".wav")==0;
}
std::wstring leaf(const std::wstring& s) { auto n=s.find_last_of(L"\\/"); return n==s.npos ? s : s.substr(n+1); }
std::wstring uniquePath(const std::wstring& folder, std::wstring name) {
    name=leaf(name);
    for(auto& c:name) if(c<32 || wcschr(L"<>:\"/\\|?*",c)) c=L'_';
    if(name.empty() || name==L"." || name==L"..") name=L"sample.wav";
    std::wstring p=folder+L"\\"+name;
    auto dot=name.find_last_of(L'.'); if(dot==name.npos) dot=name.size();
    for(int i=1; GetFileAttributesW(p.c_str())!=INVALID_FILE_ATTRIBUTES && i<10000; ++i)
        p=folder+L"\\"+name.substr(0,dot)+L" ("+std::to_wstring(i)+L")"+name.substr(dot);
    return p;
}

template<class T> const IID& webIid();
#define WEB_IID(T) template<> const IID& webIid<T>() { return IID_##T; }
WEB_IID(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)
WEB_IID(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)
WEB_IID(ICoreWebView2DownloadStartingEventHandler)
WEB_IID(ICoreWebView2StateChangedEventHandler)
WEB_IID(ICoreWebView2NewWindowRequestedEventHandler)
WEB_IID(ICoreWebView2NavigationCompletedEventHandler)
#undef WEB_IID

// Small, reference-counted native WebView2 callback. The callback owns its captures.
template<class Interface, class... Args> class Callback final : public Interface {
    std::atomic<ULONG> refs{1};
    std::function<HRESULT(Args...)> fn;
public:
    explicit Callback(std::function<HRESULT(Args...)> f):fn(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if(!out) return E_POINTER; *out=nullptr;
        if(IsEqualIID(id,IID_IUnknown) || IsEqualIID(id,webIid<Interface>())) {
            *out=static_cast<Interface*>(this); AddRef(); return S_OK;
        } return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { auto n=--refs; if(!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override { return fn(args...); }
};

class Editor;
struct BrowserSession;
class Plugin final : public IComponent, public IAudioProcessor, public IEditController {
    std::atomic<uint32> refs{1};
    IComponentHandler* handler=nullptr;
    std::shared_ptr<BrowserSession> browserSession;
public:
    ~Plugin() { if(handler) handler->release(); }
    tresult PLUGIN_API queryInterface(const TUID id, void** out) override {
        if(!out) return kInvalidArgument; *out=nullptr;
        if(same(id,INLINE_UID_OF(FUnknown)) || same(id,INLINE_UID_OF(IPluginBase)) || same(id,INLINE_UID_OF(IComponent))) *out=static_cast<IComponent*>(this);
        else if(same(id,INLINE_UID_OF(IAudioProcessor))) *out=static_cast<IAudioProcessor*>(this);
        else if(same(id,INLINE_UID_OF(IEditController))) *out=static_cast<IEditController*>(this);
        if(!*out) return kNoInterface; addRef(); return kResultOk;
    }
    uint32 PLUGIN_API addRef() override { return ++refs; }
    uint32 PLUGIN_API release() override { auto n=--refs; if(!n) delete this; return n; }
    tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API terminate() override { if(handler) { handler->release(); handler=nullptr; } return kResultOk; }
    tresult PLUGIN_API getControllerClassId(TUID) override { return kResultFalse; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection dir) override { return type==kAudio && dir==kOutput ? 1 : 0; }
    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& b) override {
        if(type!=kAudio || dir!=kOutput || index!=0) return kInvalidArgument;
        std::memset(&b,0,sizeof(b)); b.mediaType=type; b.direction=dir; b.channelCount=2;
        const char* name="Preview"; for(int i=0;name[i];++i) b.name[i]=name[i];
        b.busType=kMain; b.flags=BusInfo::kDefaultActive; return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&,RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType type,BusDirection dir,int32 index,TBool) override {
        return type==kAudio && dir==kOutput && index==0 ? kResultOk : kInvalidArgument;
    }
    tresult PLUGIN_API setActive(TBool) override { return kResultOk; }
    tresult PLUGIN_API setState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API getState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement*,int32 ni,SpeakerArrangement* out,int32 no) override {
        return ni==0 && no==1 && out && out[0]==SpeakerArr::kStereo ? kResultOk : kResultFalse;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection dir,int32 index,SpeakerArrangement& arr) override {
        if(dir!=kOutput || index!=0) return kInvalidArgument; arr=SpeakerArr::kStereo; return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 size) override { return size==kSample32 || size==kSample64 ? kResultOk : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override { return 0; }
    tresult PLUGIN_API setupProcessing(ProcessSetup&) override { return kResultOk; }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    tresult PLUGIN_API process(ProcessData& d) override {
        if(d.outputs && d.numOutputs>0 && d.numSamples>0) {
            auto& b=d.outputs[0];
            for(int32 c=0;c<b.numChannels && c<64;++c) {
                if(d.symbolicSampleSize==kSample32 && b.channelBuffers32 && b.channelBuffers32[c]) std::fill_n(b.channelBuffers32[c],d.numSamples,0.0f);
                if(d.symbolicSampleSize==kSample64 && b.channelBuffers64 && b.channelBuffers64[c]) std::fill_n(b.channelBuffers64[c],d.numSamples,0.0);
                b.silenceFlags |= uint64(1)<<c;
            }
        } return kResultOk;
    }
    uint32 PLUGIN_API getTailSamples() override { return kNoTail; }
    tresult PLUGIN_API setComponentState(IBStream*) override { return kResultOk; }
    int32 PLUGIN_API getParameterCount() override { return 0; }
    tresult PLUGIN_API getParameterInfo(int32,ParameterInfo&) override { return kInvalidArgument; }
    tresult PLUGIN_API getParamStringByValue(ParamID,ParamValue,String128) override { return kInvalidArgument; }
    tresult PLUGIN_API getParamValueByString(ParamID,TChar*,ParamValue&) override { return kInvalidArgument; }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID,ParamValue v) override { return v; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID,ParamValue v) override { return v; }
    ParamValue PLUGIN_API getParamNormalized(ParamID) override { return 0; }
    tresult PLUGIN_API setParamNormalized(ParamID,ParamValue) override { return kInvalidArgument; }
    tresult PLUGIN_API setComponentHandler(IComponentHandler* h) override {
        if(h) h->addRef(); if(handler) handler->release(); handler=h; return kResultOk;
    }
    IPlugView* PLUGIN_API createView(FIDString name) override;
};

// Windows file drag protocol, understood by Explorer and DAW file drop targets.
class FormatEnum final : public IEnumFORMATETC {
    std::atomic<ULONG> refs{1}; bool done=false;
public:
    explicit FormatEnum(bool d=false):done(d) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** p) override {
        if(!p) return E_POINTER; *p=nullptr;
        if(IsEqualIID(id,IID_IUnknown)||IsEqualIID(id,IID_IEnumFORMATETC)) { *p=this; AddRef(); return S_OK; } return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { auto n=--refs; if(!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE Next(ULONG count,FORMATETC* f,ULONG* fetched) override {
        if(!f || (count!=1 && !fetched)) return E_INVALIDARG;
        ULONG n=0; if(count && !done) { f[0]={CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL}; done=true; n=1; }
        if(fetched) *fetched=n; return n==count ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG n) override { bool available=!done; done=true; return n==0 || (n==1 && available) ? S_OK : S_FALSE; }
    HRESULT STDMETHODCALLTYPE Reset() override { done=false; return S_OK; }
    HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** p) override { if(!p) return E_POINTER; *p=new FormatEnum(done); return S_OK; }
};
class FileData final : public IDataObject, public IDropSource {
    std::atomic<ULONG> refs{1}; std::vector<std::wstring> paths;
public:
    explicit FileData(std::vector<std::wstring> p):paths(std::move(p)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** p) override {
        if(!p) return E_POINTER; *p=nullptr;
        if(IsEqualIID(id,IID_IUnknown)||IsEqualIID(id,IID_IDataObject)) *p=static_cast<IDataObject*>(this);
        else if(IsEqualIID(id,IID_IDropSource)) *p=static_cast<IDropSource*>(this);
        if(!*p) return E_NOINTERFACE; AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { auto n=--refs; if(!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* f) override {
        if(!f) return E_POINTER;
        return f->cfFormat==CF_HDROP && f->dwAspect==DVASPECT_CONTENT && f->lindex==-1 && (f->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* f,STGMEDIUM* m) override {
        if(!m) return E_POINTER; auto hr=QueryGetData(f); if(FAILED(hr)) return hr;
        if(paths.empty()) return E_INVALIDARG;
        SIZE_T chars=1;
        for(const auto& path:paths) chars+=path.size()+1;
        SIZE_T bytes=sizeof(DROPFILES)+chars*sizeof(wchar_t);
        HGLOBAL h=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,bytes); if(!h) return E_OUTOFMEMORY;
        auto* d=static_cast<DROPFILES*>(GlobalLock(h)); if(!d) { GlobalFree(h); return E_OUTOFMEMORY; }
        d->pFiles=sizeof(DROPFILES); d->fWide=TRUE;
        auto* dest=reinterpret_cast<wchar_t*>(reinterpret_cast<char*>(d)+sizeof(DROPFILES));
        for(const auto& path:paths) {
            std::memcpy(dest,path.c_str(),(path.size()+1)*sizeof(wchar_t));
            dest+=path.size()+1;
        }
        GlobalUnlock(h); m->tymed=TYMED_HGLOBAL; m->hGlobal=h; m->pUnkForRelease=nullptr; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*,STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*,FORMATETC* out) override { if(out) out->ptd=nullptr; return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*,STGMEDIUM*,BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD dir,IEnumFORMATETC** p) override {
        if(!p) return E_POINTER; *p=nullptr; if(dir!=DATADIR_GET) return E_NOTIMPL; *p=new FormatEnum; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*,DWORD,IAdviseSink*,DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape,DWORD keys) override {
        if(escape) return DRAGDROP_S_CANCEL; return (keys & MK_LBUTTON) ? S_OK : DRAGDROP_S_DROP;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
};

struct BrowserState {
    bool alive=true, visible=true;
    HWND parent=nullptr;
    std::wstring home;
    ICoreWebView2Controller* controller=nullptr;
    ICoreWebView2* web=nullptr;
    ~BrowserState() { close(); }
    void close() {
        alive=false;
        if(web) { web->Release(); web=nullptr; }
        if(controller) { controller->Close(); controller->Release(); controller=nullptr; }
    }
};
// The component owns the browser session. Editors may be destroyed and recreated
// by the host while the component remains in the project.
struct BrowserSession {
    HWND parking=nullptr;
    bool oleReady=false;
    std::vector<std::shared_ptr<BrowserState>> browsers;
    std::vector<shelf::sites::Site> sites;
    int tab=0,firstSite=0;
    bool ensureParking() {
        if(parking && IsWindow(parking)) return true;
        auto hr=OleInitialize(nullptr); oleReady=SUCCEEDED(hr);
        parking=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"LoopShelf browser session",
            WS_POPUP,0,0,960,680,nullptr,nullptr,selfModule(),nullptr);
        if(!parking && oleReady) { OleUninitialize(); oleReady=false; }
        return parking!=nullptr;
    }
    void park() {
        for(auto& b:browsers) if(b) {
            b->visible=false;
            if(b->controller) {
                b->controller->put_IsVisible(FALSE);
                b->controller->put_ParentWindow(parking);
            }
            b->parent=parking;
        }
    }
    void attach(HWND parent) {
        for(auto& b:browsers) if(b) {
            b->parent=parent;
            if(b->controller) {
                b->controller->put_ParentWindow(parent);
                b->controller->NotifyParentWindowPositionChanged();
            }
        }
    }
    ~BrowserSession() {
        for(auto& b:browsers) if(b) b->close();
        if(parking) DestroyWindow(parking);
        if(oleReady) OleUninitialize();
    }
};
constexpr UINT kWeb=101,kLibrary=102,kBack=103,kForward=104,kHome=105,kExternal=106,
    kBandLab=113,kSettings=114,kAddSite=115,kSitePrev=116,kSiteNext=117,kSiteBase=1000,
    kImport=107,kPlay=108,kStop=109,kFolder=110,kList=111,kStatus=112;
constexpr UINT_PTR kRefreshTimer=1;
constexpr std::array<const wchar_t*,2> homeUrls{
    L"https://www.looperman.com/loops", L"https://www.bandlab.com/sounds/browse"
};
constexpr int kLibraryTab=-1;
constexpr UINT kSitesChanged=WM_APP+43;
constexpr int kContentTop=52,kBrowserTop=94;
using shelf::settings::tr;

class Editor final : public IPlugView {
    std::atomic<uint32> refs{1};
    ViewRect rect{0,0,960,680};
    IPlugFrame* frame=nullptr;
    HWND window=nullptr, status=nullptr, tooltip=nullptr;
    std::shared_ptr<BrowserSession> session;
    std::vector<std::shared_ptr<BrowserState>>& browsers;
    std::vector<shelf::sites::Site>& sites;
    std::vector<HWND> siteButtons;
    int& firstSite;
    std::unique_ptr<shelf::LibraryPanel> panel;
    HFONT font=nullptr;
    HBRUSH background=nullptr;
    int& tab;
    bool oleReady=false;
    std::wstring folder;
    static constexpr wchar_t className[]=L"LoopShelfVstEditorWindow";
    HWND control(const wchar_t* type,const wchar_t* label,DWORD style,UINT id) {
        HWND h=CreateWindowExW(0,type,label,WS_CHILD|WS_VISIBLE|style,0,0,10,10,window,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),selfModule(),nullptr);
        if(h) SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(font?font:GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        return h;
    }
    HWND item(UINT id) const { return GetDlgItem(window,id); }
    void place(UINT id,int x,int y,int w,int h) { if(auto c=item(id)) MoveWindow(c,x,y,std::max(1,w),std::max(1,h),TRUE); }
    void message(const std::wstring& s) { if(status) SetWindowTextW(status,s.c_str()); }
    int siteWidth(int index) const {
        if(index==0) return 106;
        if(index==1) return 96;
        HDC dc=GetDC(window); if(!dc) return 110;
        auto old=SelectObject(dc,font); SIZE size{};
        GetTextExtentPoint32W(dc,sites[index].name.c_str(),static_cast<int>(sites[index].name.size()),&size);
        SelectObject(dc,old); ReleaseDC(window,dc);
        return std::clamp(static_cast<int>(size.cx)+24,76,150);
    }
    int sitesEnd(int width) const { return width-232; }
    bool overflow(int width) const {
        int total=0; for(size_t i=0;i<sites.size();++i) total+=siteWidth(static_cast<int>(i))+5;
        return total>sitesEnd(width)-42-70;
    }
    void ensureSite(int index) {
        if(index<0 || index>=static_cast<int>(sites.size()) || !window) return;
        RECT r{}; GetClientRect(window,&r);
        if(!overflow(r.right)) { firstSite=0; return; }
        int capacity=sitesEnd(r.right)-42-32-98;
        if(index<firstSite) firstSite=index;
        int total=0; for(int i=firstSite;i<=index;++i) total+=siteWidth(i)+5;
        while(total>capacity && firstSite<index) { total-=siteWidth(firstSite)+5; ++firstSite; }
    }
    void layoutSites(int width) {
        int end=sitesEnd(width), plus=end-42;
        bool scroll=overflow(width);
        if(!scroll) firstSite=0;
        firstSite=std::clamp(firstSite,0,std::max(0,static_cast<int>(sites.size())-1));
        place(kAddSite,plus,10,34,32);
        place(kSitePrev,70,10,24,32); place(kSiteNext,plus-28,10,24,32);
        ShowWindow(item(kSitePrev),scroll?SW_SHOW:SW_HIDE); ShowWindow(item(kSiteNext),scroll?SW_SHOW:SW_HIDE);
        EnableWindow(item(kSitePrev),firstSite>0);
        int x=scroll?98:70, limit=scroll?plus-32:plus-4;
        int last=firstSite-1;
        for(size_t i=0;i<siteButtons.size();++i) {
            int w=siteWidth(static_cast<int>(i));
            bool show=static_cast<int>(i)>=firstSite && x+w<=limit;
            ShowWindow(siteButtons[i],show?SW_SHOW:SW_HIDE);
            if(show) { MoveWindow(siteButtons[i],x,10,w,32,TRUE); x+=w+5; last=static_cast<int>(i); }
        }
        EnableWindow(item(kSiteNext),last+1<static_cast<int>(sites.size()));
    }
    void syncSites(const std::wstring& preferred={}) {
        auto custom=shelf::sites::load();
        std::vector<shelf::sites::Site> next{{L"Looperman",homeUrls[0]},{L"BandLab",homeUrls[1]}};
        next.insert(next.end(),custom.begin(),custom.end());
        std::wstring selected=preferred;
        if(selected.empty() && tab>=0 && tab<static_cast<int>(sites.size())) selected=sites[tab].url;
        std::vector<std::shared_ptr<BrowserState>> nextBrowsers(next.size());
        for(size_t i=0;i<next.size();++i) for(size_t j=0;j<sites.size();++j)
            if(next[i].url==sites[j].url && j<browsers.size() && browsers[j]) {
                nextBrowsers[i]=std::move(browsers[j]); break;
            }
        for(auto& b:browsers) if(b) b->close();
        browsers=std::move(nextBrowsers); sites=std::move(next);
        for(HWND h:siteButtons) if(IsWindow(h)) DestroyWindow(h);
        siteButtons.clear();
        for(size_t i=0;i<sites.size();++i)
            siteButtons.push_back(control(L"BUTTON",sites[i].name.c_str(),WS_TABSTOP|BS_OWNERDRAW,kSiteBase+static_cast<UINT>(i)));
        int target=selected.empty()?0:-1;
        for(size_t i=0;i<sites.size();++i) if(sites[i].url==selected) { target=static_cast<int>(i); break; }
        if(tab==kLibraryTab && preferred.empty()) target=kLibraryTab;
        else if(target<0) target=0;
        tab=target; ensureSite(tab); layout(); mode(tab);
    }
    void manageSites() {
        auto custom=shelf::sites::load(), before=custom;
        shelf::sites::Manager manager;
        if(!manager.run(window,selfModule(),custom)) return;
        if(!shelf::sites::save(custom)) {
            MessageBoxW(window,tr(L"Could not save sites.",L"Не удалось сохранить сайты."),L"LoopShelf",MB_OK|MB_ICONERROR); return;
        }
        std::wstring added;
        for(auto& s:custom) {
            bool exists=false; for(auto& old:before) if(old.url==s.url) { exists=true; break; }
            if(!exists) added=s.url;
        }
        syncSites(added);
        std::lock_guard<std::mutex> lock(shelf::settings::windowsMutex);
        for(HWND h:shelf::settings::windows) if(h!=window) PostMessageW(h,kSitesChanged,0,0);
    }
    void appearance() {
        if(!window) return;
        if(background) DeleteObject(background);
        background=CreateSolidBrush(shelf::theme::bg);
        SetWindowTextW(item(kLibrary),tr(L"Library",L"Библиотека"));
        SetWindowTextW(item(kBack),tr(L"Back",L"Назад"));
        SetWindowTextW(item(kForward),tr(L"Forward",L"Вперёд"));
        SetWindowTextW(item(kHome),tr(L"Home",L"Главная"));
        SetWindowTextW(item(kExternal),tr(L"Open in browser",L"Открыть в браузере"));
        if(tooltip) {
            TOOLINFOW ti{}; ti.cbSize=sizeof(ti); ti.uFlags=TTF_IDISHWND; ti.hwnd=window;
            ti.uId=reinterpret_cast<UINT_PTR>(item(kSettings));
            ti.lpszText=const_cast<wchar_t*>(tr(L"Settings",L"Настройки"));
            SendMessageW(tooltip,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&ti));
            ti.uId=reinterpret_cast<UINT_PTR>(item(kAddSite));
            ti.lpszText=const_cast<wchar_t*>(tr(L"Manage sites",L"Управление сайтами"));
            SendMessageW(tooltip,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&ti));
        }
        if(panel) panel->applyAppearance();
        if(tab!=kLibraryTab) mode(tab);
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
    }
    void drawToolbar(HDC dc) {
        RECT r{}; GetClientRect(window,&r);
        using namespace shelf::theme;
        RECT top{0,0,r.right,kContentTop}; fill(dc,top,bg);
        auto old=SelectObject(dc,font);
        RECT sitesLabel{12,0,66,kContentTop}, files{r.right-222,0,r.right-168,kContentTop};
        label(dc,sitesLabel,tr(L"Sites",L"Сайты"),muted); label(dc,files,tr(L"Files",L"Файлы"),muted);
        SelectObject(dc,old);
        RECT divider{r.right-232,10,r.right-231,42}; fill(dc,divider,line);
        RECT edge{0,kContentTop-1,r.right,kContentTop}; fill(dc,edge,line);
        if(tab!=kLibraryTab) {
            RECT nav{0,kContentTop,r.right,kBrowserTop}; fill(dc,nav,shelf::theme::panel);
            RECT lower{0,kBrowserTop-1,r.right,kBrowserTop}; fill(dc,lower,line);
        }
    }
    void layout() {
        if(!window) return; RECT r{}; GetClientRect(window,&r); int w=r.right,h=r.bottom;
        layoutSites(w); place(kLibrary,w-164,10,112,32);
        place(kSettings,w-48,8,38,36);
        place(kBack,12,56,70,30); place(kForward,88,56,78,30); place(kHome,172,56,72,30);
        place(kExternal,250,56,150,30);
        place(kStatus,10,h-29,w-20,23);
        if(panel && panel->handle()) MoveWindow(panel->handle(),0,kContentTop,w,std::max(1,h-kContentTop),TRUE);
        RECT b{0,kBrowserTop,w,std::max(kBrowserTop+1,h-33)};
        for(auto& browser:browsers) if(browser && browser->controller) browser->controller->put_Bounds(b);
    }
    std::shared_ptr<BrowserState> activeBrowser() const {
        return tab>=0 && tab<static_cast<int>(browsers.size()) ? browsers[tab] : nullptr;
    }
    void mode(int selected) {
        if(selected!=kLibraryTab && (selected<0 || selected>=static_cast<int>(sites.size()))) return;
        tab=selected;
        bool lib=tab==kLibraryTab;
        if(!lib) { ensureSite(tab); layout(); }
        for(UINT id:{kBack,kForward,kHome,kExternal}) ShowWindow(item(id),lib?SW_HIDE:SW_SHOW);
        if(status) ShowWindow(status,lib?SW_HIDE:SW_SHOW);
        if(panel) panel->show(lib);
        InvalidateRect(item(kLibrary),nullptr,TRUE);
        for(HWND h:siteButtons) InvalidateRect(h,nullptr,TRUE);
        if(window) { RECT toolbar{0,0,1800,kBrowserTop}; InvalidateRect(window,&toolbar,TRUE); }
        for(size_t i=0;i<browsers.size();++i) if(browsers[i]) {
            browsers[i]->visible=tab==static_cast<int>(i);
            if(browsers[i]->controller) browsers[i]->controller->put_IsVisible(browsers[i]->visible);
        }
        if(!lib) {
            message(tr(L"Use the site's search, filters and player. WAV downloads appear in Library.",
                L"Поиск и прослушивание доступны на сайте. Скачанные WAV появятся в библиотеке."));
            if(!browsers[tab]) startBrowser(tab);
        }
        layout();
    }
    void dragPaths(const std::vector<std::wstring>& paths) {
        if(paths.empty() || !oleReady) return;
        PlaySoundW(nullptr,nullptr,0);
        auto* data=new FileData(paths); DWORD effect=0; ReleaseCapture();
        DoDragDrop(static_cast<IDataObject*>(data),static_cast<IDropSource*>(data),DROPEFFECT_COPY,&effect);
        data->Release();
    }

    static void configureWeb(const std::shared_ptr<BrowserState>& s) {
        if(!s->controller || FAILED(s->controller->get_CoreWebView2(&s->web)) || !s->web) return;
        std::weak_ptr<BrowserState> weak=s;
        using Download=Callback<ICoreWebView2DownloadStartingEventHandler,ICoreWebView2*,ICoreWebView2DownloadStartingEventArgs*>;
        auto* dl=new Download([weak](ICoreWebView2*,ICoreWebView2DownloadStartingEventArgs* args)->HRESULT {
            auto state=weak.lock(); if(!state || !state->alive || !args) return S_OK;
            LPWSTR raw=nullptr; if(FAILED(args->get_ResultFilePath(&raw)) || !raw) return S_OK;
            std::wstring name=leaf(raw); CoTaskMemFree(raw);
            auto dest=libraryFolder();
            if(!isWave(name) || dest.empty()) return S_OK; // Leave other downloads to the browser.
            auto path=uniquePath(dest,name);
            if(SUCCEEDED(args->put_ResultFilePath(path.c_str()))) {
                args->put_Handled(TRUE);
                SetWindowTextW(GetDlgItem(state->parent,kStatus),(std::wstring(tr(L"Downloading: ",L"Загрузка: "))+name).c_str());
                ICoreWebView2DownloadOperation* op=nullptr;
                if(SUCCEEDED(args->get_DownloadOperation(&op)) && op) {
                    using Changed=Callback<ICoreWebView2StateChangedEventHandler,ICoreWebView2DownloadOperation*,IUnknown*>;
                    auto* changed=new Changed([weak,name](ICoreWebView2DownloadOperation* sender,IUnknown*)->HRESULT {
                        auto b=weak.lock(); if(!b || !b->alive || !sender) return S_OK;
                        COREWEBVIEW2_DOWNLOAD_STATE st{}; sender->get_State(&st);
                        if(st==COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) {
                            SetWindowTextW(GetDlgItem(b->parent,kStatus),(std::wstring(tr(L"Saved to Library: ",L"Сохранено в библиотеку: "))+name).c_str());
                            PostMessageW(b->parent,WM_APP+10,0,0);
                        } else if(st==COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED)
                            SetWindowTextW(GetDlgItem(b->parent,kStatus),tr(L"Download interrupted. Try again on the site.",L"Загрузка прервана. Повторите её на сайте."));
                        return S_OK;
                    });
                    EventRegistrationToken token{}; op->add_StateChanged(changed,&token); changed->Release(); op->Release();
                }
            }
            return S_OK;
        });
        ICoreWebView2_4* web4=nullptr;
        if(SUCCEEDED(s->web->QueryInterface(IID_ICoreWebView2_4,reinterpret_cast<void**>(&web4))) && web4) {
            EventRegistrationToken token{}; web4->add_DownloadStarting(dl,&token); web4->Release();
        }
        dl->Release();
        using NewWindow=Callback<ICoreWebView2NewWindowRequestedEventHandler,ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs*>;
        auto* nw=new NewWindow([weak](ICoreWebView2* web,ICoreWebView2NewWindowRequestedEventArgs* args)->HRESULT {
            auto b=weak.lock(); if(!b || !b->alive || !web || !args) return S_OK;
            LPWSTR uri=nullptr; if(SUCCEEDED(args->get_Uri(&uri)) && uri) {
                if(_wcsnicmp(uri,L"https://",8)==0 || _wcsnicmp(uri,L"http://",7)==0) { args->put_Handled(TRUE); web->Navigate(uri); }
                CoTaskMemFree(uri);
            } return S_OK;
        });
        EventRegistrationToken token{}; s->web->add_NewWindowRequested(nw,&token); nw->Release();
        using Navigation=Callback<ICoreWebView2NavigationCompletedEventHandler,ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs*>;
        auto* nav=new Navigation([weak](ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs* args)->HRESULT {
            auto b=weak.lock(); if(!b || !b->alive || !b->visible || !args) return S_OK;
            BOOL ok=FALSE; args->get_IsSuccess(&ok);
            SetWindowTextW(GetDlgItem(b->parent,kStatus),ok ? tr(L"Use the site's search, filters and player. WAV downloads appear in Library.",L"Поиск и прослушивание доступны на сайте. WAV появятся в библиотеке.") : tr(L"Page failed to load. Check the connection or use Open in browser.",L"Страница не загрузилась. Проверьте соединение или откройте сайт в браузере."));
            return S_OK;
        });
        s->web->add_NavigationCompleted(nav,&token); nav->Release();
        s->controller->put_IsVisible(s->visible ? TRUE : FALSE);
        RECT r{}; GetClientRect(s->parent,&r); RECT bounds{0,kBrowserTop,r.right,std::max(LONG(kBrowserTop+1),r.bottom-33)};
        s->controller->put_Bounds(bounds); s->web->Navigate(s->home.c_str());
    }
    void startBrowser(int index) {
        auto browser=std::make_shared<BrowserState>();
        browsers[index]=browser; browser->parent=window; browser->visible=tab==index; browser->home=sites[index].url;
        auto weak=std::weak_ptr<BrowserState>(browser);
        static HMODULE loader=LoadLibraryW((moduleFolder()+L"\\WebView2Loader.dll").c_str());
        using CreateEnv=HRESULT (STDAPICALLTYPE*)(PCWSTR,PCWSTR,ICoreWebView2EnvironmentOptions*,ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
        auto create=loader ? reinterpret_cast<CreateEnv>(GetProcAddress(loader,"CreateCoreWebView2EnvironmentWithOptions")) : nullptr;
        if(!create) { message(tr(L"WebView2 loader missing. Use Open in browser.",L"Не найден WebView2. Откройте сайт в браузере.")); return; }
        // Keep the loader loaded while asynchronous callbacks may still be running.
        auto root=rootFolder(); if(root.empty()) { message(tr(L"Cannot create the browser data folder.",L"Не удалось создать папку браузера.")); return; }
        auto userData=root+L"\\WebView";
        using Env=Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,HRESULT,ICoreWebView2Environment*>;
        auto* envHandler=new Env([weak](HRESULT hr,ICoreWebView2Environment* env)->HRESULT {
            auto b=weak.lock(); if(!b || !b->alive) return S_OK;
            if(FAILED(hr) || !env) { SetWindowTextW(GetDlgItem(b->parent,kStatus),tr(L"WebView2 unavailable. Install Microsoft Edge WebView2 Runtime or use Open in browser.",L"WebView2 недоступен. Установите его или откройте сайт в браузере.")); return S_OK; }
            using Controller=Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,HRESULT,ICoreWebView2Controller*>;
            auto* controllerHandler=new Controller([weak](HRESULT result,ICoreWebView2Controller* c)->HRESULT {
                auto s=weak.lock(); if(!s || !s->alive) { if(c) c->Close(); return S_OK; }
                if(FAILED(result) || !c) { SetWindowTextW(GetDlgItem(s->parent,kStatus),tr(L"Cannot start WebView2. Use Open in browser.",L"Не удалось запустить WebView2. Откройте сайт в браузере.")); return S_OK; }
                c->AddRef(); s->controller=c;
                c->put_ParentWindow(s->parent);
                configureWeb(s); return S_OK;
            });
            auto result=env->CreateCoreWebView2Controller(b->parent,controllerHandler); controllerHandler->Release();
            if(FAILED(result)) SetWindowTextW(GetDlgItem(b->parent,kStatus),tr(L"Cannot create browser window. Use Open in browser.",L"Не удалось создать окно браузера."));
            return S_OK;
        });
        auto hr=create(nullptr,userData.c_str(),nullptr,envHandler); envHandler->Release();
        if(FAILED(hr)) message(tr(L"Cannot start WebView2. Install its runtime or use Open in browser.",L"Не удалось запустить WebView2. Откройте сайт в браузере."));
    }

    static LRESULT CALLBACK windowProc(HWND h,UINT m,WPARAM w,LPARAM l) {
        auto* self=reinterpret_cast<Editor*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(m==WM_NCCREATE) {
            self=static_cast<Editor*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self)); self->window=h;
        }
        if(!self) return DefWindowProcW(h,m,w,l);
        if(m==WM_SIZE) { self->ensureSite(self->tab); self->layout(); return 0; }
        if(m==WM_ERASEBKGND) { RECT r{}; GetClientRect(h,&r); shelf::theme::fill(reinterpret_cast<HDC>(w),r,shelf::theme::bg); return 1; }
        if(m==WM_PAINT) {
            PAINTSTRUCT ps{}; HDC dc=BeginPaint(h,&ps); self->drawToolbar(dc); EndPaint(h,&ps); return 0;
        }
        if(m==shelf::settings::changedMessage) { self->appearance(); return 0; }
        if(m==kSitesChanged) { self->syncSites(); return 0; }
        if(m==WM_CTLCOLORSTATIC) {
            HDC dc=reinterpret_cast<HDC>(w); SetTextColor(dc,shelf::theme::muted); SetBkColor(dc,shelf::theme::bg);
            return reinterpret_cast<LRESULT>(self->background);
        }
        if(m==WM_DRAWITEM) {
            auto* d=reinterpret_cast<DRAWITEMSTRUCT*>(l);
            if(d && d->CtlID==kSettings) shelf::theme::gear(*d);
            else if(d) {
                bool selected=d->CtlID==kLibrary?self->tab==kLibraryTab:
                    d->CtlID>=kSiteBase && static_cast<int>(d->CtlID-kSiteBase)==self->tab;
                shelf::theme::button(*d,selected || d->CtlID==kAddSite);
            }
            return TRUE;
        }
        if(m==WM_APP+10) { if(self->panel) self->panel->refresh(); return 0; }
        if(m==WM_COMMAND && HIWORD(w)==BN_CLICKED) {
            UINT id=LOWORD(w);
            if(id>=kSiteBase && id<kSiteBase+self->sites.size()) {
                self->mode(static_cast<int>(id-kSiteBase)); return 0;
            }
            switch(LOWORD(w)) {
                case kLibrary: self->mode(kLibraryTab); break;
                case kAddSite: self->manageSites(); break;
                case kSitePrev: if(self->firstSite>0) { --self->firstSite; self->layout(); } break;
                case kSiteNext: if(self->firstSite+1<static_cast<int>(self->sites.size())) { ++self->firstSite; self->layout(); } break;
                case kSettings: shelf::settings::menu(h,self->item(kSettings)); break;
                case kBack: { auto b=self->activeBrowser(); if(b && b->web) b->web->GoBack(); break; }
                case kForward: { auto b=self->activeBrowser(); if(b && b->web) b->web->GoForward(); break; }
                case kHome: { auto b=self->activeBrowser(); if(b && b->web) b->web->Navigate(b->home.c_str()); break; }
                case kExternal: {
                    auto b=self->activeBrowser(); if(!b) break;
                    LPWSTR uri=nullptr;
                    if(b->web) b->web->get_Source(&uri);
                    bool http=uri && (_wcsnicmp(uri,L"https://",8)==0 || _wcsnicmp(uri,L"http://",7)==0);
                    ShellExecuteW(h,L"open",http?uri:b->home.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
                    if(uri) CoTaskMemFree(uri);
                    break;
                }
            } return 0;
        }
        return DefWindowProcW(h,m,w,l);
    }
    bool makeWindow(HWND parent) {
        shelf::settings::load();
        INITCOMMONCONTROLSEX common{sizeof(common),ICC_WIN95_CLASSES}; InitCommonControlsEx(&common);
        WNDCLASSEXW wc{}; wc.cbSize=sizeof(wc); wc.lpfnWndProc=windowProc; wc.hInstance=selfModule();
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hbrBackground=nullptr; wc.lpszClassName=className;
        font=CreateFontW(-15,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        background=CreateSolidBrush(shelf::theme::bg);
        if(!RegisterClassExW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
        window=CreateWindowExW(0,className,L"LoopShelf",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
            0,0,rect.getWidth(),rect.getHeight(),parent,nullptr,selfModule(),this);
        if(!window) return false;
        session->attach(window);
        for(auto pair:std::vector<std::pair<UINT,const wchar_t*>>{{kAddSite,L"+"},{kSitePrev,L"‹"},{kSiteNext,L"›"},{kLibrary,tr(L"Library",L"Библиотека")},{kBack,tr(L"Back",L"Назад")},
            {kForward,tr(L"Forward",L"Вперёд")},{kHome,tr(L"Home",L"Главная")},{kExternal,tr(L"Open in browser",L"Открыть в браузере")},{kSettings,L""}})
            control(L"BUTTON",pair.second,WS_TABSTOP|BS_OWNERDRAW,pair.first);
        tooltip=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP,
            CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,window,nullptr,selfModule(),nullptr);
        if(tooltip) {
            TOOLINFOW ti{}; ti.cbSize=sizeof(ti); ti.uFlags=TTF_IDISHWND|TTF_SUBCLASS; ti.hwnd=window;
            ti.uId=reinterpret_cast<UINT_PTR>(item(kSettings)); ti.lpszText=const_cast<wchar_t*>(tr(L"Settings",L"Настройки"));
            SendMessageW(tooltip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&ti));
            ti.uId=reinterpret_cast<UINT_PTR>(item(kAddSite)); ti.lpszText=const_cast<wchar_t*>(tr(L"Manage sites",L"Управление сайтами"));
            SendMessageW(tooltip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&ti));
        }
        status=control(L"STATIC",L"",SS_LEFT|SS_NOPREFIX,kStatus);
        folder=libraryFolder();
        panel=std::make_unique<shelf::LibraryPanel>(window,selfModule(),folder,
            [this](const std::vector<std::wstring>& paths){dragPaths(paths);});
        shelf::settings::attach(window);
        syncSites(); return true;
    }
    void closeWindow() {
        if(window) shelf::settings::detach(window);
        if(window) session->park();
        panel.reset();
        if(window) {
            DestroyWindow(window); window=nullptr; status=nullptr; tooltip=nullptr;
        }
        if(font) { DeleteObject(font); font=nullptr; }
        if(background) { DeleteObject(background); background=nullptr; }
        if(oleReady) { OleUninitialize(); oleReady=false; }
        PlaySoundW(nullptr,nullptr,0);
        siteButtons.clear();
    }
public:
    explicit Editor(std::shared_ptr<BrowserSession> s)
        :session(std::move(s)),browsers(session->browsers),sites(session->sites),
         firstSite(session->firstSite),tab(session->tab) {}
    ~Editor() { closeWindow(); if(frame) frame->release(); }
    tresult PLUGIN_API queryInterface(const TUID id,void** out) override {
        if(!out) return kInvalidArgument; *out=nullptr;
        if(same(id,INLINE_UID_OF(FUnknown)) || same(id,INLINE_UID_OF(IPlugView))) { *out=static_cast<IPlugView*>(this); addRef(); return kResultOk; }
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refs; }
    uint32 PLUGIN_API release() override { auto n=--refs; if(!n) delete this; return n; }
    tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override { return type && !std::strcmp(type,kPlatformTypeHWND) ? kResultOk : kResultFalse; }
    tresult PLUGIN_API attached(void* parent,FIDString type) override {
        if(!parent || window || isPlatformTypeSupported(type)!=kResultOk) return kInvalidArgument;
        if(!session->ensureParking()) return kInternalError;
        auto hr=OleInitialize(nullptr); oleReady=SUCCEEDED(hr);
        if(!makeWindow(static_cast<HWND>(parent))) { closeWindow(); return kInternalError; }
        return kResultOk;
    }
    tresult PLUGIN_API removed() override { closeWindow(); return kResultOk; }
    tresult PLUGIN_API onWheel(float) override { return kResultFalse; }
    tresult PLUGIN_API onKeyDown(char16,int16,int16) override { return kResultFalse; }
    tresult PLUGIN_API onKeyUp(char16,int16,int16) override { return kResultFalse; }
    tresult PLUGIN_API getSize(ViewRect* r) override { if(!r) return kInvalidArgument; *r=rect; return kResultOk; }
    tresult PLUGIN_API onSize(ViewRect* r) override {
        if(!r) return kInvalidArgument; rect=*r;
        if(window) MoveWindow(window,0,0,rect.getWidth(),rect.getHeight(),TRUE);
        layout(); return kResultOk;
    }
    tresult PLUGIN_API onFocus(TBool) override { return kResultOk; }
    tresult PLUGIN_API setFrame(IPlugFrame* f) override { if(f) f->addRef(); if(frame) frame->release(); frame=f; return kResultOk; }
    tresult PLUGIN_API canResize() override { return kResultTrue; }
    tresult PLUGIN_API checkSizeConstraint(ViewRect* r) override {
        if(!r) return kInvalidArgument;
        r->right=r->left+std::clamp(r->getWidth(),720,1800); r->bottom=r->top+std::clamp(r->getHeight(),480,1200); return kResultOk;
    }
};
constexpr wchar_t Editor::className[];
IPlugView* PLUGIN_API Plugin::createView(FIDString name) {
    if(!name || std::strcmp(name,ViewType::kEditor)) return nullptr;
    if(!browserSession) browserSession=std::make_shared<BrowserSession>();
    return new Editor(browserSession);
}

class Factory final : public IPluginFactory2 {
    std::atomic<uint32> refs{1};
public:
    tresult PLUGIN_API queryInterface(const TUID id,void** out) override {
        if(!out) return kInvalidArgument; *out=nullptr;
        if(same(id,INLINE_UID_OF(FUnknown)) || same(id,INLINE_UID_OF(IPluginFactory)) || same(id,INLINE_UID_OF(IPluginFactory2))) {
            *out=static_cast<IPluginFactory2*>(this); addRef(); return kResultOk;
        } return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refs; }
    uint32 PLUGIN_API release() override { auto n=--refs; if(!n) delete this; return n; }
    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* p) override {
        if(!p) return kInvalidArgument; std::memset(p,0,sizeof(*p));
        std::strcpy(p->vendor,"LoopShelf"); p->flags=PFactoryInfo::kUnicode; return kResultOk;
    }
    int32 PLUGIN_API countClasses() override { return 1; }
    tresult PLUGIN_API getClassInfo(int32 i,PClassInfo* p) override {
        if(i!=0 || !p) return kInvalidArgument; std::memset(p,0,sizeof(*p));
        std::memcpy(p->cid,pluginId,16); p->cardinality=PClassInfo::kManyInstances;
        std::strcpy(p->category,kVstAudioEffectClass); std::strcpy(p->name,"LoopShelf"); return kResultOk;
    }
    tresult PLUGIN_API getClassInfo2(int32 i,PClassInfo2* p) override {
        if(i!=0 || !p) return kInvalidArgument; std::memset(p,0,sizeof(*p));
        std::memcpy(p->cid,pluginId,16); p->cardinality=PClassInfo::kManyInstances;
        std::strcpy(p->category,kVstAudioEffectClass); std::strcpy(p->name,"LoopShelf");
        std::strcpy(p->subCategories,"Instrument"); std::strcpy(p->vendor,"LoopShelf");
        std::strcpy(p->version,"0.8.0"); std::strcpy(p->sdkVersion,"VST 3.8"); return kResultOk;
    }
    tresult PLUGIN_API createInstance(FIDString cid,FIDString id,void** out) override {
        if(!out) return kInvalidArgument; *out=nullptr;
        if(!same(cid,pluginId)) return kResultFalse;
        auto* p=new Plugin; auto result=p->queryInterface(id,out); p->release(); return result;
    }
};
} // namespace

// On Windows x64 the calling convention is unified. Export the undecorated name
// required by VST3 even when building with the GNU Windows toolchain.
extern "C" __declspec(dllexport) Steinberg::IPluginFactory* GetPluginFactory() { return new Factory; }
extern "C" __declspec(dllexport) bool InitDll() { return true; }
extern "C" __declspec(dllexport) bool ExitDll() { return true; }
