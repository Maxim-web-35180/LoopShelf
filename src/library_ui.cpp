#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <mmsystem.h>
#include <uxtheme.h>
#include "library_ui.h"
#include "library.h"
#include "ui_theme.h"
#include "ui_settings.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace shelf {
namespace {
struct Job { std::wstring path; Signature sig; };
class Worker {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Job> jobs;
    std::vector<Sample> results;
    std::thread thread;
    std::atomic<bool> stopping{false};
    void run() {
        for(;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock,[&]{return stopping || !jobs.empty();});
                if(stopping) return;
                job=std::move(jobs.front()); jobs.pop_front();
            }
            Sample result;
            try { result=analyse(job.path,job.sig,&stopping); }
            catch(...) { result.path=job.path; result.signature=job.sig; result.title=displayName(job.path); result.analysed=true; }
            if(stopping) return;
            std::lock_guard<std::mutex> lock(mutex); results.push_back(std::move(result));
        }
    }
public:
    ~Worker() { stop(); }
    void add(Job job) {
        std::lock_guard<std::mutex> lock(mutex);
        if(!thread.joinable()) { stopping=false; thread=std::thread([this]{run();}); }
        jobs.push_back(std::move(job)); cv.notify_one();
    }
    std::vector<Sample> take() {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<Sample> out; out.swap(results); return out;
    }
    void stop() {
        stopping=true; cv.notify_all(); if(thread.joinable()) thread.join();
        std::lock_guard<std::mutex> lock(mutex); jobs.clear(); results.clear();
    }
};
enum : UINT {
    Import=201, Play, Stop, Folder, Search, List, Waveform, DetailTitle, BpmLabel, BpmEdit,
    KeyLabel, KeyEdit, NotesLabel, NotesEdit, Save, Reanalyse, DetailHint, Footer, Heading, Count, SearchLabel, DeleteSample,
    SortMenu, SortDirection
};
const wchar_t* panelClass=L"LoopShelfLibraryPanel";
using settings::tr;
const wchar_t* columnName(int i) {
    const wchar_t* en[]={L"Sample",L"BPM",L"Key",L"Length",L"Modified",L"Notes",L"#"};
    const wchar_t* ru[]={L"Семпл",L"BPM",L"Тональность",L"Длина",L"Изменён",L"Заметки",L"№"};
    return i>=0 && i<7 ? tr(en[i],ru[i]) : L"";
}
int keyOrder(const std::wstring& key) {
    if(key.empty()) return -1;
    int pitch=-1;
    switch(towupper(key[0])) {
        case L'C': pitch=0; break; case L'D': pitch=2; break; case L'E': pitch=4; break;
        case L'F': pitch=5; break; case L'G': pitch=7; break; case L'A': pitch=9; break; case L'B': pitch=11; break;
    }
    if(pitch<0) return -1;
    if(key.size()>1 && key[1]==L'#') ++pitch;
    if(key.size()>1 && key[1]==L'b') --pitch;
    return ((pitch+12)%12)*2+(key.back()==L'm'?1:0);
}
int naturalCompare(const std::wstring& a,const std::wstring& b) {
    int result=CompareStringEx(LOCALE_NAME_USER_DEFAULT,NORM_IGNORECASE|SORT_DIGITSASNUMBERS,
        a.c_str(),-1,b.c_str(),-1,nullptr,nullptr,0);
    return result?result-CSTR_EQUAL:_wcsicmp(a.c_str(),b.c_str());
}
std::wstring fold(std::wstring s) { if(!s.empty()) CharLowerBuffW(&s[0],static_cast<DWORD>(s.size())); return s; }
std::wstring text(HWND h) {
    int n=GetWindowTextLengthW(h); if(n<=0) return {};
    std::wstring s(n+1,L'\0'); GetWindowTextW(h,&s[0],n+1); s.resize(n); return s;
}
std::wstring stripped(std::wstring s) {
    auto a=s.find_first_not_of(L" \t\r\n"); if(a==s.npos) return {};
    auto b=s.find_last_not_of(L" \t\r\n"); return s.substr(a,b-a+1);
}
bool waveFile(const std::wstring& s) { return s.size()>4 && _wcsicmp(s.c_str()+s.size()-4,L".wav")==0; }
std::wstring leaf(const std::wstring& s) { auto n=s.find_last_of(L"\\/"); return n==s.npos?s:s.substr(n+1); }
std::wstring uniquePath(const std::wstring& folder,const std::wstring& name) {
    std::wstring p=folder+L"\\"+name; auto dot=name.find_last_of(L'.'); if(dot==name.npos) dot=name.size();
    for(int i=1;GetFileAttributesW(p.c_str())!=INVALID_FILE_ATTRIBUTES && i<10000;++i)
        p=folder+L"\\"+name.substr(0,dot)+L" ("+std::to_wstring(i)+L")"+name.substr(dot);
    return p;
}
Signature signature(const WIN32_FIND_DATAW& d) {
    return {(uint64_t(d.nFileSizeHigh)<<32)|d.nFileSizeLow,
            (uint64_t(d.ftLastWriteTime.dwHighDateTime)<<32)|d.ftLastWriteTime.dwLowDateTime};
}
const wchar_t* sourceName(Source s) {
    switch(s) {
        case Source::Tag: return tr(L"file metadata",L"метаданные файла");
        case Source::Estimated: return tr(L"audio estimate",L"оценка по аудио");
        case Source::Manual: return tr(L"manual",L"вручную");
        default: return tr(L"unknown",L"неизвестно");
    }
}
}

struct LibraryPanel::Impl {
    HWND window=nullptr,list=nullptr,header=nullptr;
    HINSTANCE instance=nullptr;
    HFONT normal=nullptr,small=nullptr,heading=nullptr;
    HBRUSH bgBrush=nullptr,fieldBrush=nullptr,panelBrush=nullptr;
    HIMAGELIST rowImages=nullptr;
    std::wstring folder,active,query;
    std::function<void(const std::vector<std::wstring>&)> drag;
    std::map<std::wstring,Sample> samples;
    std::map<std::wstring,Signature> pending;
    std::vector<std::wstring> visible;
    Worker worker;
    PreviewPlayer preview;
    std::wstring previewPath;
    double previewPosition=0;
    bool waveDragging=false;
    int sortColumn=6,hoverColumn=-1; bool ascending=true,building=false,shown=false,needsRebuild=false;
    int ticks=0; ULONGLONG searchChanged=0,lastRebuild=0;
    POINT mouseDown{}; bool pressed=false,deferredClick=false;
    std::wstring pressedPath;

    Impl(HWND parent,HINSTANCE mod,std::wstring dir,std::function<void(const std::vector<std::wstring>&)> d)
        :instance(mod),folder(std::move(dir)),drag(std::move(d)) {
        bgBrush=CreateSolidBrush(theme::bg); fieldBrush=CreateSolidBrush(theme::field); panelBrush=CreateSolidBrush(theme::panel);
        normal=CreateFontW(-16,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        small=CreateFontW(-13,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        heading=CreateFontW(-21,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        INITCOMMONCONTROLSEX common{sizeof(INITCOMMONCONTROLSEX),ICC_LISTVIEW_CLASSES|ICC_STANDARD_CLASSES};
        InitCommonControlsEx(&common);
        WNDCLASSEXW wc{}; wc.cbSize=sizeof(wc); wc.lpfnWndProc=proc; wc.hInstance=instance;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hbrBackground=nullptr; wc.lpszClassName=panelClass;
        RegisterClassExW(&wc);
        window=CreateWindowExW(0,panelClass,L"",WS_CHILD|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
            0,0,100,100,parent,nullptr,instance,this);
    }
    ~Impl() {
        preview.stop();
        worker.stop();
        if(window) DestroyWindow(window);
        if(rowImages) ImageList_Destroy(rowImages);
        if(normal) DeleteObject(normal); if(small) DeleteObject(small); if(heading) DeleteObject(heading);
        if(bgBrush) DeleteObject(bgBrush); if(fieldBrush) DeleteObject(fieldBrush); if(panelBrush) DeleteObject(panelBrush);
    }
    HWND child(UINT id) const { return GetDlgItem(window,id); }
    HWND control(const wchar_t* cls,const wchar_t* caption,DWORD style,UINT id,HFONT font=nullptr,DWORD ex=0) {
        auto h=CreateWindowExW(ex,cls,caption,WS_CHILD|WS_VISIBLE|style,0,0,10,10,window,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),instance,nullptr);
        if(h) SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(font?font:normal),TRUE);
        return h;
    }
    void place(UINT id,int x,int y,int w,int h) { if(auto c=child(id)) MoveWindow(c,x,y,std::max(1,w),std::max(1,h),TRUE); }
    void set(UINT id,const std::wstring& s) { if(auto c=child(id)) SetWindowTextW(c,s.c_str()); }
    void footer(const std::wstring& s) { set(Footer,s); }
    void createControls() {
        control(L"STATIC",tr(L"Sample library",L"Библиотека семплов"),SS_LEFT,Heading,heading);
        control(L"STATIC",L"",SS_RIGHT,Count,small);
        for(auto p:std::vector<std::pair<UINT,const wchar_t*>>{{Import,tr(L"Import WAV",L"Импорт WAV")},{Play,tr(L"Play",L"Слушать")},{Stop,tr(L"Stop",L"Стоп")},{Folder,tr(L"Open folder",L"Папка")},{DeleteSample,tr(L"Delete",L"Удалить")},{Reanalyse,tr(L"Re-analyse",L"Анализ")},{SortMenu,L""},{SortDirection,L""}})
            control(L"BUTTON",p.second,WS_TABSTOP|BS_OWNERDRAW,p.first);
        control(L"STATIC",tr(L"Search",L"Поиск"),SS_LEFT|SS_CENTERIMAGE,SearchLabel,small);
        control(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Search,normal,WS_EX_CLIENTEDGE);
        SendMessageW(child(Search),EM_SETLIMITTEXT,256,0);
        list=control(WC_LISTVIEWW,L"",WS_TABSTOP|LVS_REPORT|LVS_SHOWSELALWAYS,List,normal);
        if(list) {
            ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
            ListView_SetBkColor(list,theme::row); ListView_SetTextBkColor(list,theme::row); ListView_SetTextColor(list,theme::text);
            SetWindowTheme(list,L"",L"");
            rowImages=ImageList_Create(1,40,ILC_COLOR32,1,1);
            if(rowImages) ListView_SetImageList(list,rowImages,LVSIL_SMALL);
            const int widths[]={260,68,108,76,142,120,54};
            for(int i=0;i<7;++i) {
                LVCOLUMNW col{}; col.mask=LVCF_TEXT|LVCF_WIDTH|LVCF_FMT; col.pszText=const_cast<wchar_t*>(columnName(i));
                col.cx=widths[i]; col.fmt=LVCFMT_LEFT; ListView_InsertColumn(list,i,&col);
            }
            int order[]={6,0,1,2,3,4,5}; ListView_SetColumnOrderArray(list,7,order);
            header=ListView_GetHeader(list);
            if(header) SetWindowTheme(header,L"",L"");
            if(header) SetWindowSubclass(header,headerProc,1,reinterpret_cast<DWORD_PTR>(this));
            SetWindowSubclass(list,listProc,1,reinterpret_cast<DWORD_PTR>(this));
        }
        auto wave=control(L"STATIC",L"",SS_OWNERDRAW|SS_NOTIFY,Waveform);
        if(wave) SetWindowSubclass(wave,waveProc,1,reinterpret_cast<DWORD_PTR>(this));
        control(L"STATIC",tr(L"Sample details",L"Информация о семпле"),SS_LEFT|SS_NOPREFIX,DetailTitle,normal);
        control(L"STATIC",L"BPM",SS_LEFT|SS_CENTERIMAGE,BpmLabel,small);
        control(L"STATIC",L"",SS_LEFT|SS_CENTERIMAGE,BpmEdit,normal);
        control(L"STATIC",tr(L"Key",L"Тональность"),SS_LEFT|SS_CENTERIMAGE,KeyLabel,small);
        control(L"STATIC",L"",SS_LEFT|SS_CENTERIMAGE,KeyEdit,normal);
        control(L"STATIC",tr(L"Notes",L"Заметки"),SS_LEFT|SS_CENTERIMAGE,NotesLabel,small);
        control(L"STATIC",L"",SS_LEFT|SS_NOPREFIX,NotesEdit,normal);
        control(L"STATIC",L"",SS_LEFT|SS_NOPREFIX,DetailHint,small);
        control(L"STATIC",L"",SS_LEFT|SS_NOPREFIX,Footer,small);
        footer(tr(L"Select with Ctrl or Shift. Drag selected rows into FL Studio.",L"Выделяйте с Ctrl или Shift. Перетащите выбранные строки в FL Studio."));
        updateSortLabels();
        layout(); SetTimer(window,1,250,nullptr); SetTimer(window,2,30,nullptr);
    }
    void layout() {
        if(!window) return; RECT r{}; GetClientRect(window,&r); int w=r.right,h=r.bottom;
        place(Heading,12,8,220,26); place(Count,238,10,std::max(30,w-518),22);
        place(SortMenu,w-274,5,222,32); place(SortDirection,w-46,5,34,32);
        place(Import,12,40,96,32); place(Play,114,40,61,32); place(Stop,181,40,61,32); place(Folder,248,40,104,32);
        place(DeleteSample,358,40,78,32);
        place(SearchLabel,w-238,40,46,32); place(Search,w-186,43,174,26);
        int detail=std::max(170,h-190);
        place(List,12,81,w-24,std::max(60,detail-91));
        int left=w<840?190:235, x=left+32;
        place(Waveform,20,detail+12,left,112);
        place(DetailTitle,x,detail+7,w-x-24,24);
        place(BpmLabel,x,detail+35,38,27); place(BpmEdit,x+42,detail+35,66,27);
        place(KeyLabel,x+112,detail+35,100,27); place(KeyEdit,x+216,detail+35,55,27);
        place(Reanalyse,x+276,detail+32,std::min(96,std::max(62,w-x-290)),32);
        place(NotesLabel,x,detail+68,100,20); place(NotesEdit,x,detail+90,w-x-24,26);
        place(DetailHint,x,detail+122,w-x-24,22);
        place(Footer,12,h-25,w-24,20);
        if(list) {
            int fixed=54+68+108+76+142+120;
            ListView_SetColumnWidth(list,0,std::max(160,w-24-fixed-18));
        }
        InvalidateRect(window,nullptr,TRUE);
    }
    void paintBackground(HDC dc) {
        RECT r{}; GetClientRect(window,&r); theme::fill(dc,r,theme::bg);
        RECT panel{12,std::max(170L,r.bottom-190),r.right-12,r.bottom-32};
        HBRUSH b=CreateSolidBrush(theme::panel); HPEN p=CreatePen(PS_SOLID,1,theme::line);
        auto ob=SelectObject(dc,b),op=SelectObject(dc,p);
        RoundRect(dc,panel.left,panel.top,panel.right,panel.bottom,10,10);
        SelectObject(dc,ob); SelectObject(dc,op); DeleteObject(b); DeleteObject(p);
    }

    std::wstring cell(const Sample& s,int col) const {
        switch(col) {
            case 0: return s.title;
            case 1: return bpmText(s);
            case 2: return keyText(s);
            case 3: return durationText(s.duration);
            case 4: return modifiedText(s.signature.modified);
            case 5: return s.notes;
            case 6: return s.number?std::to_wstring(s.number):L"—";
            default: return {};
        }
    }
    int compare(const Sample& a,const Sample& b) const {
        auto numeric=[](double x,double y) { return x<y?-1:x>y?1:0; };
        auto missing=[](bool x,bool y) { return x==y?0:x?1:-1; };
        int v=0, m=0;
        switch(sortColumn) {
            case 6: m=missing(!a.number,!b.number); v=a.number<b.number?-1:a.number>b.number?1:0; break;
            case 1: m=missing(a.bpm<=0,b.bpm<=0); v=numeric(a.bpm,b.bpm); break;
            case 2: {
                int x=keyOrder(a.key),y=keyOrder(b.key);
                m=missing(x<0,y<0); v=numeric(x,y); break;
            }
            case 3: m=missing(a.duration<=0,b.duration<=0); v=numeric(a.duration,b.duration); break;
            case 4: v=a.signature.modified<b.signature.modified?-1:a.signature.modified>b.signature.modified?1:0; break;
            case 5: m=missing(a.notes.empty(),b.notes.empty()); v=naturalCompare(a.notes,b.notes); break;
            default: v=naturalCompare(a.title,b.title); break;
        }
        if(m) return m; // Unknown values stay at the bottom in both directions.
        if(v) return ascending?v:-v;
        v=naturalCompare(a.title,b.title);
        return v?v:_wcsicmp(a.path.c_str(),b.path.c_str());
    }
    bool matches(const Sample& s) const {
        if(query.empty()) return true;
        return fold(s.title+L" "+s.path+L" "+s.key+L" "+s.notes+L" "+bpmText(s,false)).find(query)!=std::wstring::npos;
    }
    std::wstring selectedPath() const {
        if(!list) return {};
        int i=ListView_GetNextItem(list,-1,LVNI_SELECTED|LVNI_FOCUSED);
        if(i<0) i=ListView_GetNextItem(list,-1,LVNI_SELECTED);
        return i>=0 && static_cast<size_t>(i)<visible.size()?visible[i]:L"";
    }
    std::vector<std::wstring> selectedPaths() const {
        std::vector<std::wstring> paths;
        if(list) for(int i=ListView_GetNextItem(list,-1,LVNI_SELECTED);i>=0;i=ListView_GetNextItem(list,i,LVNI_SELECTED))
            if(static_cast<size_t>(i)<visible.size()) paths.push_back(visible[i]);
        return paths;
    }
    void updateCount() {
        std::wstring s=std::to_wstring(visible.size())+tr(L" of ",L" из ")+std::to_wstring(samples.size())+tr(L" samples",L" семплов");
        if(list) {
            int count=ListView_GetSelectedCount(list);
            if(count>1) s+=std::wstring(tr(L"  •  Selected: ",L"  •  Выбрано: "))+std::to_wstring(count);
        }
        if(!pending.empty()) s+=std::wstring(tr(L"  •  Analysing ",L"  •  Анализ "))+std::to_wstring(pending.size());
        set(Count,s);
    }
    void enqueue(const Sample& s) {
        auto p=pending.find(s.path); if(p!=pending.end() && p->second==s.signature) return;
        try { worker.add({s.path,s.signature}); pending[s.path]=s.signature; }
        catch(...) { footer(tr(L"Could not start audio analysis.",L"Не удалось запустить анализ.")); }
    }
    void updateSortLabels() {
        set(SortMenu,std::wstring(tr(L"Sort",L"Сортировка"))+L": "+columnName(sortColumn)+L" ▾");
        set(SortDirection,ascending?L"↑":L"↓");
    }
    void applyAppearance() {
        if(!window) return;
        if(bgBrush) DeleteObject(bgBrush);
        if(fieldBrush) DeleteObject(fieldBrush);
        if(panelBrush) DeleteObject(panelBrush);
        bgBrush=CreateSolidBrush(theme::bg); fieldBrush=CreateSolidBrush(theme::field); panelBrush=CreateSolidBrush(theme::panel);
        set(Heading,tr(L"Sample library",L"Библиотека семплов"));
        set(Import,tr(L"Import WAV",L"Импорт WAV")); set(Play,tr(L"Play",L"Слушать"));
        set(Stop,tr(L"Stop",L"Стоп")); set(Folder,tr(L"Open folder",L"Папка"));
        set(DeleteSample,tr(L"Delete",L"Удалить")); set(Reanalyse,tr(L"Re-analyse",L"Анализ"));
        set(SearchLabel,tr(L"Search",L"Поиск")); set(KeyLabel,tr(L"Key",L"Тональность")); set(NotesLabel,tr(L"Notes",L"Заметки"));
        if(list) {
            ListView_SetBkColor(list,theme::row); ListView_SetTextBkColor(list,theme::row);
            ListView_SetTextColor(list,theme::text);
            for(int i=0;i<7;++i) {
                LVCOLUMNW col{}; col.mask=LVCF_TEXT; col.pszText=const_cast<wchar_t*>(columnName(i));
                ListView_SetColumn(list,i,&col);
            }
        }
        updateSortLabels(); updateCount(); fillDetails();
        footer(tr(L"Select with Ctrl or Shift. Drag selected rows into FL Studio.",L"Выделяйте с Ctrl или Shift. Перетащите выбранные строки в FL Studio."));
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
    }
    void chooseSort(int col,bool toggle) {
        if(col<0 || col>=7) return;
        if(col==sortColumn && toggle) ascending=!ascending;
        else if(col!=sortColumn) { sortColumn=col; ascending=col!=4; }
        updateSortLabels(); rebuild();
    }
    void sortPopup() {
        HMENU menu=CreatePopupMenu(); if(!menu) return;
        for(int i:{6,0,1,2,3,4,5}) AppendMenuW(menu,MF_STRING|(i==sortColumn?MF_CHECKED:0),500+i,columnName(i));
        RECT r{}; GetWindowRect(child(SortMenu),&r);
        int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_LEFTALIGN|TPM_TOPALIGN,r.left,r.bottom,0,window,nullptr);
        DestroyMenu(menu);
        if(cmd>=500 && cmd<507) chooseSort(cmd-500,false);
    }
    void fillDetails() {
        auto it=samples.find(active); bool has=it!=samples.end();
        if(previewPath!=active) {
            preview.stop(); previewPath=active; previewPosition=0; waveDragging=false;
        }
        for(UINT id:{Reanalyse,Play,DeleteSample}) EnableWindow(child(id),has);
        if(has) {
            const auto& s=it->second;
            set(DetailTitle,s.title);
            set(BpmEdit,bpmText(s)); set(KeyEdit,keyText(s));
            set(NotesEdit,s.notes.empty()?L"—":s.notes);
            std::wstring hint=std::wstring(tr(L"BPM: ",L"BPM: "))+sourceName(s.bpmSource)+
                tr(L"  •  Key: ",L"  •  Тональность: ")+sourceName(s.keySource);
            if(s.sampleRate) hint+=L"  •  "+std::to_wstring(s.sampleRate)+L" Hz";
            if(s.channels) hint+=s.channels==1?tr(L"  •  Mono",L"  •  Моно"):L"  •  "+std::to_wstring(s.channels)+tr(L" ch",L" кан.");
            set(DetailHint,hint);
        } else {
            set(DetailTitle,tr(L"Sample details",L"Информация о семпле"));
            set(BpmEdit,L"—"); set(KeyEdit,L"—"); set(NotesEdit,L"—");
            set(DetailHint,tr(L"Select a sample to see its details.",L"Выберите семпл для просмотра информации."));
        }
        if(auto h=child(Waveform)) InvalidateRect(h,nullptr,TRUE);
    }
    void selectActive() {
        updateCount();
        auto next=selectedPath(); if(next==active) return;
        active=std::move(next); fillDetails();
    }
    void rebuild() {
        if(!list) return;
        auto paths=selectedPaths();
        std::set<std::wstring> selectedPathsSet(paths.begin(),paths.end());
        std::vector<std::wstring> next;
        for(const auto& kv:samples) if(matches(kv.second)) next.push_back(kv.first);
        std::stable_sort(next.begin(),next.end(),[&](const auto& a,const auto& b){return compare(samples.at(a),samples.at(b))<0;});
        int top=ListView_GetTopIndex(list);
        SendMessageW(list,WM_SETREDRAW,FALSE,0);
        building=true; visible=std::move(next); ListView_DeleteAllItems(list);
        int selected=-1,firstSelected=-1;
        for(size_t i=0;i<visible.size();++i) {
            auto& s=samples.at(visible[i]); auto title=cell(s,0);
            LVITEMW item{}; item.mask=LVIF_TEXT; item.iItem=static_cast<int>(i); item.pszText=const_cast<wchar_t*>(title.c_str());
            int row=ListView_InsertItem(list,&item); if(row<0) continue;
            for(int col=1;col<7;++col) { auto value=cell(s,col); ListView_SetItemText(list,row,col,const_cast<wchar_t*>(value.c_str())); }
            if(selectedPathsSet.count(visible[i])) {
                ListView_SetItemState(list,row,LVIS_SELECTED,LVIS_SELECTED);
                if(firstSelected<0) firstSelected=row;
                if(visible[i]==active) selected=row;
            }
        }
        if(selected<0) selected=firstSelected;
        if(selected<0 && !visible.empty()) selected=0;
        if(selected>=0) ListView_SetItemState(list,selected,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        if(top>0 && top<static_cast<int>(visible.size())) ListView_EnsureVisible(list,top,FALSE);
        building=false;
        auto nextActive=selected>=0?visible[static_cast<size_t>(selected)]:L"";
        if(nextActive!=active) { active=nextActive; fillDetails(); }
        else fillDetails();
        needsRebuild=false; lastRebuild=GetTickCount64();
        SendMessageW(list,WM_SETREDRAW,TRUE,0);
        updateCount(); if(header) InvalidateRect(header,nullptr,TRUE); InvalidateRect(list,nullptr,TRUE);
    }
    void scan() {
        if(folder.empty()) return;
        std::set<std::wstring> seen; bool changed=false;
        WIN32_FIND_DATAW d{}; auto pattern=folder+L"\\*.wav";
        HANDLE h=FindFirstFileW(pattern.c_str(),&d);
        if(h!=INVALID_HANDLE_VALUE) {
            do {
                if((d.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) || !waveFile(d.cFileName)) continue;
                auto path=folder+L"\\"+d.cFileName; seen.insert(path); auto sig=signature(d);
                auto it=samples.find(path);
                if(it!=samples.end() && it->second.signature==sig) continue;
                // Skip files that are still being written by the browser.
                HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
                if(f==INVALID_HANDLE_VALUE) continue; CloseHandle(f);
                auto s=loadCached(path,sig);
                samples[path]=std::move(s); changed=true;
                if(!samples[path].analysed) enqueue(samples[path]);
            } while(FindNextFileW(h,&d)); FindClose(h);
        } else if(GetLastError()!=ERROR_FILE_NOT_FOUND) return;
        uint64_t highest=0;
        for(const auto& entry:samples) highest=std::max(highest,entry.second.number);
        std::vector<std::pair<uint64_t,std::wstring>> unnumbered;
        for(const auto& entry:samples) if(!entry.second.number) {
            WIN32_FILE_ATTRIBUTE_DATA attrs{}; GetFileAttributesExW(entry.first.c_str(),GetFileExInfoStandard,&attrs);
            uint64_t created=(uint64_t(attrs.ftCreationTime.dwHighDateTime)<<32)|attrs.ftCreationTime.dwLowDateTime;
            unnumbered.emplace_back(created,entry.first);
        }
        std::sort(unnumbered.begin(),unnumbered.end());
        for(const auto& entry:unnumbered) {
            auto& s=samples.at(entry.second); s.number=allocateSampleNumber(highest);
            highest=s.number; saveCached(s); changed=true;
        }
        for(auto it=samples.begin();it!=samples.end();) {
            if(!seen.count(it->first)) {
                if(active==it->first) active.clear();
                pending.erase(it->first); it=samples.erase(it); changed=true;
            } else ++it;
        }
        if(changed) rebuild(); else updateCount();
    }
    void drain() {
        auto results=worker.take(); bool changed=false;
        for(auto& result:results) {
            auto p=pending.find(result.path);
            if(p!=pending.end() && p->second==result.signature) pending.erase(p);
            auto it=samples.find(result.path);
            if(it==samples.end() || it->second.signature!=result.signature || !result.analysed) continue;
            auto& current=it->second;
            result.number=current.number;
            if(current.titleManual) { result.title=current.title; result.titleManual=true; }
            if(current.notesManual) { result.notes=current.notes; result.notesManual=true; }
            if(current.bpmSource==Source::Manual) { result.bpm=current.bpm; result.bpmSource=Source::Manual; }
            if(current.keySource==Source::Manual) { result.key=current.key; result.keySource=Source::Manual; }
            current=std::move(result); saveCached(current); changed=true;
        }
        if(changed) { needsRebuild=true; updateCount(); }
    }
    void importFiles() {
        std::vector<wchar_t> buf(65536,0); OPENFILENAMEW of{};
        of.lStructSize=sizeof(of); of.hwndOwner=window; of.lpstrFile=buf.data(); of.nMaxFile=static_cast<DWORD>(buf.size());
        of.lpstrFilter=settings::russian.load()?L"Файлы WAV (*.wav)\0*.wav\0Все файлы\0*.*\0\0":L"WAV files (*.wav)\0*.wav\0All files\0*.*\0\0";
        of.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_ALLOWMULTISELECT|OFN_NOCHANGEDIR;
        if(!GetOpenFileNameW(&of)) return;
        std::wstring first=buf.data(); const wchar_t* next=buf.data()+first.size()+1; int count=0;
        auto copy=[&](const std::wstring& src) {
            if(waveFile(src) && !folder.empty() && CopyFileW(src.c_str(),uniquePath(folder,leaf(src)).c_str(),TRUE)) ++count;
        };
        if(!*next) copy(first);
        else while(*next) { std::wstring name=next; copy(first+L"\\"+name); next+=name.size()+1; }
        scan(); footer(std::wstring(tr(L"Imported WAV files: ",L"Импортировано WAV: "))+std::to_wstring(count));
    }
    void invalidateWave() { if(auto h=child(Waveform)) InvalidateRect(h,nullptr,FALSE); }
    void stopPreview() {
        preview.stop(); previewPosition=0; waveDragging=false; invalidateWave();
    }
    void play() {
        if(active.empty() || !samples.count(active)) return;
        if(previewPath!=active) { previewPath=active; previewPosition=0; }
        if(previewPosition>=0.999) previewPosition=0;
        if(preview.play(active,previewPosition)) footer(std::wstring(tr(L"Playing: ",L"Сейчас играет "))+samples.at(active).title);
        else footer(tr(L"Windows could not play this WAV file.",L"Не удалось воспроизвести WAV."));
        invalidateWave();
    }
    void deleteSample() {
        if(list && ListView_GetSelectedCount(list)>1) {
            footer(tr(L"Select one sample to delete.",L"Для удаления выберите один семпл.")); return;
        }
        const auto path=selectedPath();
        auto it=samples.find(path);
        if(path.empty() || path!=active || it==samples.end()) return;
        const auto expected=it->second.signature;
        const auto prompt=std::wstring(tr(L"Move this WAV to the Recycle Bin?",L"Переместить WAV в корзину?"))+L"\n\n"+leaf(path);
        if(MessageBoxW(window,prompt.c_str(),tr(L"Delete sample",L"Удаление семпла"),MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
        // The file may have changed while the confirmation dialog was open.
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&data)) {
            scan(); footer(tr(L"The file is no longer available.",L"Файл больше недоступен.")); return;
        }
        Signature actual{(uint64_t(data.nFileSizeHigh)<<32)|data.nFileSizeLow,
            (uint64_t(data.ftLastWriteTime.dwHighDateTime)<<32)|data.ftLastWriteTime.dwLowDateTime};
        if(actual!=expected || (data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) {
            scan(); footer(tr(L"The file changed. Select it again before deleting.",L"Файл изменился. Выберите его заново.")); return;
        }
        stopPreview();
        IFileOperation* operation=nullptr;
        IShellItem* item=nullptr;
        HRESULT hr=CoCreateInstance(CLSID_FileOperation,nullptr,CLSCTX_INPROC_SERVER,IID_IFileOperation,reinterpret_cast<void**>(&operation));
        if(SUCCEEDED(hr)) hr=operation->SetOwnerWindow(window);
        if(SUCCEEDED(hr)) hr=operation->SetOperationFlags(FOF_ALLOWUNDO|FOF_NOCONFIRMATION|FOF_WANTNUKEWARNING|FOF_SILENT|FOFX_RECYCLEONDELETE);
        if(SUCCEEDED(hr)) hr=SHCreateItemFromParsingName(path.c_str(),nullptr,IID_IShellItem,reinterpret_cast<void**>(&item));
        if(SUCCEEDED(hr)) hr=operation->DeleteItem(item,nullptr);
        BOOL aborted=FALSE;
        if(SUCCEEDED(hr)) {
            hr=operation->PerformOperations();
            if(FAILED(operation->GetAnyOperationsAborted(&aborted))) aborted=TRUE;
        }
        if(item) item->Release();
        if(operation) operation->Release();
        // Keep cached details so restoring the file to its original path restores its notes.
        if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES) {
            footer(aborted?tr(L"Deletion cancelled.",L"Удаление отменено."):tr(L"Could not move the sample to the Recycle Bin.",L"Не удалось переместить семпл в корзину."));
            return;
        }
        active.clear(); pending.erase(path); samples.erase(path);
        rebuild(); footer(tr(L"Sample removed from the library.",L"Семпл удалён из библиотеки."));
    }
    void reanalyse() {
        if(active.empty()) return;
        auto it=samples.find(active); if(it==samples.end()) return;
        if(pending.count(active)) { footer(tr(L"Analysis is already queued.",L"Анализ уже запущен.")); return; }
        it->second.analysed=false; enqueue(it->second); updateCount();
        footer(tr(L"Re-analysis queued.",L"Повторный анализ запущен."));
    }
    void drawWave(const DRAWITEMSTRUCT& d) {
        HDC dc=d.hDC; RECT r=d.rcItem; theme::fill(dc,r,theme::field);
        auto it=samples.find(active);
        if(it==samples.end() || !it->second.analysed || it->second.duration<=0) {
            auto old=SelectObject(dc,small); theme::label(dc,r,tr(L"No waveform",L"Нет формы волны"),theme::muted,DT_CENTER|DT_VCENTER|DT_SINGLELINE); SelectObject(dc,old); return;
        }
        const auto& peaks=it->second.peaks; int mid=(r.top+r.bottom)/2, half=std::max(1L,(r.bottom-r.top)/2-8);
        RECT center{r.left+4,mid,r.right-4,mid+1}; theme::fill(dc,center,theme::line);
        unsigned peak=1; for(auto v:peaks) peak=std::max(peak,static_cast<unsigned>(v));
        int width=std::max(1L,r.right-r.left-10);
        for(size_t i=0;i<peaks.size();++i) {
            int x=r.left+5+static_cast<int>(i*width/peaks.size());
            int amp=static_cast<int>(std::sqrt(double(peaks[i])/peak)*half);
            if(amp>0) { RECT bar{x,mid-amp,x+std::max(1,width/static_cast<int>(peaks.size())-1),mid+amp}; theme::fill(dc,bar,theme::accent); }
        }
        if(previewPath==active) {
            int x=r.left+5+static_cast<int>(std::clamp(previewPosition,0.0,1.0)*width);
            RECT head{x-1,r.top+3,x+1,r.bottom-3}; theme::fill(dc,head,theme::text);
        }
    }
    void seekFromMouse(HWND h,LPARAM l) {
        RECT r{}; GetClientRect(h,&r);
        previewPath=active;
        previewPosition=std::clamp(double(GET_X_LPARAM(l)-5)/std::max(1L,r.right-10),0.0,1.0);
        invalidateWave();
    }
    static LRESULT CALLBACK waveProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
        auto* self=reinterpret_cast<Impl*>(data);
        if(m==WM_NCDESTROY) { RemoveWindowSubclass(h,waveProc,id); return DefSubclassProc(h,m,w,l); }
        if(!self) return DefSubclassProc(h,m,w,l);
        if(m==WM_SETCURSOR) { SetCursor(LoadCursorW(nullptr,IDC_HAND)); return TRUE; }
        if(m==WM_LBUTTONDOWN && self->samples.count(self->active)) {
            self->preview.stop(); self->waveDragging=true; SetCapture(h); self->seekFromMouse(h,l); return 0;
        }
        if(m==WM_MOUSEMOVE && self->waveDragging) { self->seekFromMouse(h,l); return 0; }
        if(m==WM_LBUTTONUP && self->waveDragging) {
            self->seekFromMouse(h,l); self->waveDragging=false;
            if(GetCapture()==h) ReleaseCapture();
            self->play(); return 0;
        }
        if(m==WM_CAPTURECHANGED) self->waveDragging=false;
        return DefSubclassProc(h,m,w,l);
    }
    void drawCell(NMLVCUSTOMDRAW* d) {
        int row=static_cast<int>(d->nmcd.dwItemSpec), col=d->iSubItem;
        if(row<0 || static_cast<size_t>(row)>=visible.size() || col<0 || col>=7) return;
        RECT rr{}; if(!ListView_GetItemRect(list,row,&rr,LVIR_BOUNDS)) return;
        RECT hr{}; if(!Header_GetItemRect(header,col,&hr)) return;
        MapWindowPoints(header,list,reinterpret_cast<POINT*>(&hr),2);
        RECT r{hr.left,rr.top,hr.right,rr.bottom};
        bool sel=(ListView_GetItemState(list,row,LVIS_SELECTED)&LVIS_SELECTED)!=0;
        theme::fill(d->nmcd.hdc,r,sel?theme::selected:(row%2?theme::alternate:theme::row));
        if(sel && col==6) { RECT stripe{r.left,r.top,r.left+3,r.bottom}; theme::fill(d->nmcd.hdc,stripe,theme::accent); }
        const auto& s=samples.at(visible[row]); auto value=cell(s,col);
        RECT t=r; t.left+=col==0?10:7; t.right-=6;
        auto old=SelectObject(d->nmcd.hdc,normal);
        COLORREF color=(col==1 || col==2) && value!=L"—"?theme::accent:col>=3?theme::muted:theme::text;
        theme::label(d->nmcd.hdc,t,value.c_str(),color); SelectObject(d->nmcd.hdc,old);
        RECT edge{r.right-1,r.top+3,r.right,r.bottom-3}; theme::fill(d->nmcd.hdc,edge,theme::line);
    }
    static LRESULT CALLBACK headerProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
        auto* self=reinterpret_cast<Impl*>(data);
        if(m==WM_NCDESTROY) { RemoveWindowSubclass(h,headerProc,id); return DefSubclassProc(h,m,w,l); }
        if(m==WM_MOUSEMOVE && self) {
            HDHITTESTINFO hit{}; hit.pt={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            SendMessageW(h,HDM_HITTEST,0,reinterpret_cast<LPARAM>(&hit));
            int col=(hit.flags&HHT_ONHEADER)?hit.iItem:-1;
            if(col!=self->hoverColumn) { self->hoverColumn=col; InvalidateRect(h,nullptr,FALSE); }
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0}; TrackMouseEvent(&track);
        }
        if(m==WM_MOUSELEAVE && self) { self->hoverColumn=-1; InvalidateRect(h,nullptr,FALSE); }
        if(m==WM_ERASEBKGND) return 1;
        if(m==WM_PAINT && self) {
            PAINTSTRUCT ps{}; HDC dc=BeginPaint(h,&ps); RECT all{}; GetClientRect(h,&all); theme::fill(dc,all,theme::panel);
            auto old=SelectObject(dc,self->small);
            for(int i=0;i<Header_GetItemCount(h);++i) {
                RECT r{}; if(!Header_GetItemRect(h,i,&r)) continue;
                wchar_t name[80]{}; HDITEMW item{}; item.mask=HDI_TEXT; item.pszText=name; item.cchTextMax=80; Header_GetItem(h,i,&item);
                if(i==self->hoverColumn || i==self->sortColumn) theme::fill(dc,r,i==self->sortColumn?theme::selected:theme::hover);
                RECT t=r; t.left+=8; t.right-=i==self->sortColumn?19:4;
                theme::label(dc,t,name,i==self->sortColumn?theme::accent:theme::text);
                if(i==self->sortColumn) {
                    int x=r.right-12,y=(r.top+r.bottom)/2; POINT p[3];
                    if(self->ascending) { p[0]={x-4,y+2}; p[1]={x+4,y+2}; p[2]={x,y-3}; }
                    else { p[0]={x-4,y-2}; p[1]={x+4,y-2}; p[2]={x,y+3}; }
                    auto b=CreateSolidBrush(theme::accent); auto pen=CreatePen(PS_SOLID,1,theme::accent);
                    auto ob=SelectObject(dc,b),op=SelectObject(dc,pen); Polygon(dc,p,3); SelectObject(dc,ob); SelectObject(dc,op); DeleteObject(b); DeleteObject(pen);
                }
                RECT edge{r.right-1,r.top,r.right,r.bottom}; theme::fill(dc,edge,theme::line);
            }
            SelectObject(dc,old); EndPaint(h,&ps); return 0;
        }
        return DefSubclassProc(h,m,w,l);
    }
    static LRESULT CALLBACK listProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
        auto* self=reinterpret_cast<Impl*>(data);
        if(m==WM_NCDESTROY) { RemoveWindowSubclass(h,listProc,id); return DefSubclassProc(h,m,w,l); }
        if(!self) return DefSubclassProc(h,m,w,l);
        if(m==WM_KEYDOWN && w=='A' && (GetKeyState(VK_CONTROL)&0x8000)) {
            self->building=true;
            ListView_SetItemState(h,-1,LVIS_SELECTED,LVIS_SELECTED);
            self->building=false; self->selectActive(); return 0;
        }
        if(m==WM_KEYDOWN && w==VK_DELETE) { self->deleteSample(); return 0; }
        if(m==WM_LBUTTONDOWN) {
            LVHITTESTINFO hit{}; hit.pt={GET_X_LPARAM(l),GET_Y_LPARAM(l)}; int index=ListView_HitTest(h,&hit);
            self->deferredClick=false; self->pressedPath.clear();
            if(index>=0 && static_cast<size_t>(index)<self->visible.size() &&
               ListView_GetSelectedCount(h)>1 && (ListView_GetItemState(h,index,LVIS_SELECTED)&LVIS_SELECTED) &&
               !(w&(MK_CONTROL|MK_SHIFT))) {
                // Keep the group intact until we know whether this is a drag or a click.
                SetFocus(h); SetCapture(h); self->pressed=true; self->deferredClick=true;
                self->pressedPath=self->visible[index]; self->mouseDown=hit.pt; return 0;
            }
            auto result=DefSubclassProc(h,m,w,l);
            self->pressed=index>=0 && (ListView_GetItemState(h,index,LVIS_SELECTED)&LVIS_SELECTED);
            self->mouseDown=hit.pt; return result;
        }
        if(m==WM_LBUTTONUP && self->deferredClick) {
            auto path=self->pressedPath;
            self->pressed=false; self->deferredClick=false; self->pressedPath.clear();
            if(GetCapture()==h) ReleaseCapture();
            auto it=std::find(self->visible.begin(),self->visible.end(),path);
            if(it!=self->visible.end()) {
                int index=static_cast<int>(it-self->visible.begin());
                ListView_SetItemState(h,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                ListView_SetItemState(h,index,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                self->selectActive();
            }
            return 0;
        }
        if(m==WM_LBUTTONUP || m==WM_CAPTURECHANGED) {
            self->pressed=false; self->deferredClick=false; self->pressedPath.clear();
        }
        if(m==WM_MOUSEMOVE && self->pressed && (w&MK_LBUTTON) &&
          (std::abs(GET_X_LPARAM(l)-self->mouseDown.x)>=GetSystemMetrics(SM_CXDRAG) ||
           std::abs(GET_Y_LPARAM(l)-self->mouseDown.y)>=GetSystemMetrics(SM_CYDRAG))) {
            self->pressed=false; self->deferredClick=false; self->pressedPath.clear();
            auto paths=self->selectedPaths();
            if(!paths.empty()) { self->stopPreview(); self->drag(paths); } return 0;
        }
        return DefSubclassProc(h,m,w,l);
    }
    LRESULT notify(NMHDR* n) {
        if(!n || n->hwndFrom!=list) return 0;
        if(n->code==NM_CUSTOMDRAW) {
            auto* d=reinterpret_cast<NMLVCUSTOMDRAW*>(n);
            switch(d->nmcd.dwDrawStage) {
                case CDDS_PREPAINT: return CDRF_NOTIFYITEMDRAW;
                case CDDS_ITEMPREPAINT: return CDRF_NOTIFYSUBITEMDRAW;
                case CDDS_ITEMPREPAINT|CDDS_SUBITEM: drawCell(d); return CDRF_SKIPDEFAULT;
            }
        } else if(n->code==LVN_COLUMNCLICK) {
            auto* v=reinterpret_cast<NMLISTVIEW*>(n);
            if(v->iSubItem>=0 && v->iSubItem<7) {
                chooseSort(v->iSubItem,true);
            }
        } else if(n->code==LVN_ITEMCHANGED && !building) {
            auto* v=reinterpret_cast<NMLISTVIEW*>(n);
            if((v->uChanged&LVIF_STATE) && ((v->uOldState^v->uNewState)&(LVIS_SELECTED|LVIS_FOCUSED))) selectActive();
        } else if(n->code==NM_DBLCLK) play();
        return 0;
    }
    LRESULT message(UINT m,WPARAM w,LPARAM l) {
        switch(m) {
            case WM_CREATE: createControls(); return 0;
            case WM_SIZE: layout(); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{}; HDC dc=BeginPaint(window,&ps); paintBackground(dc); EndPaint(window,&ps); return 0;
            }
            case WM_CTLCOLORSTATIC: {
                auto h=reinterpret_cast<HWND>(l); auto id=GetDlgCtrlID(h); HDC dc=reinterpret_cast<HDC>(w);
                bool detail=id==DetailTitle || id==BpmLabel || id==KeyLabel || id==NotesLabel || id==DetailHint ||
                    id==BpmEdit || id==KeyEdit || id==NotesEdit;
                SetTextColor(dc,id==Heading?theme::text:theme::muted); SetBkColor(dc,detail?theme::panel:theme::bg);
                return reinterpret_cast<LRESULT>(detail?panelBrush:bgBrush);
            }
            case WM_CTLCOLOREDIT: {
                HDC dc=reinterpret_cast<HDC>(w); SetTextColor(dc,theme::text); SetBkColor(dc,theme::field);
                return reinterpret_cast<LRESULT>(fieldBrush);
            }
            case WM_DRAWITEM: {
                auto* d=reinterpret_cast<DRAWITEMSTRUCT*>(l);
                if(d && d->CtlID==Waveform) drawWave(*d);
                else if(d) theme::button(*d,d->CtlID==SortMenu || d->CtlID==Import);
                return TRUE;
            }
            case WM_NOTIFY: return notify(reinterpret_cast<NMHDR*>(l));
            case WM_COMMAND: {
                UINT id=LOWORD(w), code=HIWORD(w);
                if(code==EN_CHANGE && id==Search) searchChanged=GetTickCount64();
                if(code==BN_CLICKED) switch(id) {
                    case Import: importFiles(); break;
                    case Play: play(); break;
                    case Stop: stopPreview(); footer(tr(L"Stopped.",L"Остановлено.")); break;
                    case Folder: if(!folder.empty()) ShellExecuteW(window,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL); break;
                    case SortMenu: sortPopup(); break;
                    case SortDirection: chooseSort(sortColumn,true); break;
                    case Reanalyse: reanalyse(); break;
                    case DeleteSample: deleteSample(); break;
                }
                return 0;
            }
            case WM_TIMER:
                if(w==2) {
                    if(preview.playing() && !waveDragging) {
                        preview.tick(); previewPosition=preview.progress(); invalidateWave();
                    }
                    return 0;
                }
                if(w==1) {
                    drain();
                    if(searchChanged && GetTickCount64()-searchChanged>=300) {
                        searchChanged=0; query=fold(stripped(text(child(Search)))); rebuild();
                    }
                    if(shown && needsRebuild && (pending.empty() || GetTickCount64()-lastRebuild>=1000)) rebuild();
                    if(shown && ++ticks%6==0) scan();
                    return 0;
                } break;
            case WM_DESTROY: KillTimer(window,1); KillTimer(window,2); return 0;
        }
        return DefWindowProcW(window,m,w,l);
    }
    static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l) {
        auto* self=reinterpret_cast<Impl*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(m==WM_NCCREATE) {
            self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->window=h; SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(!self) return DefWindowProcW(h,m,w,l);
        auto result=self->message(m,w,l);
        if(m==WM_NCDESTROY) { SetWindowLongPtrW(h,GWLP_USERDATA,0); self->window=nullptr; }
        return result;
    }
    void show(bool visibleNow) {
        if(!window) return;
        shown=visibleNow; ShowWindow(window,visibleNow?SW_SHOW:SW_HIDE);
        if(visibleNow) { scan(); if(needsRebuild) rebuild(); fillDetails(); }
        else stopPreview();
    }
};

LibraryPanel::LibraryPanel(HWND parent,HINSTANCE instance,const std::wstring& folder,std::function<void(const std::vector<std::wstring>&)> drag)
    :impl(std::make_unique<Impl>(parent,instance,folder,std::move(drag))) {}
LibraryPanel::~LibraryPanel()=default;
HWND LibraryPanel::handle() const { return impl->window; }
void LibraryPanel::show(bool visible) { impl->show(visible); }
void LibraryPanel::refresh() { impl->scan(); }
void LibraryPanel::applyAppearance() { impl->applyAppearance(); }
} // namespace shelf
