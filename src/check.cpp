#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstring>
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/gui/iplugview.h"
using namespace Steinberg;
using namespace Steinberg::Vst;
int wmain(int argc,wchar_t** argv) {
    if(argc!=2) { std::puts("Usage: check.exe <module.vst3>"); return 2; }
    auto m=LoadLibraryW(argv[1]);
    if(!m) { std::printf("LoadLibrary failed: %lu\n",GetLastError()); return 3; }
    auto* base=reinterpret_cast<unsigned char*>(m);
    auto* dos=reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt=reinterpret_cast<IMAGE_NT_HEADERS*>(base+dos->e_lfanew);
    auto* exp=reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(base+nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
    auto* names=reinterpret_cast<DWORD*>(base+exp->AddressOfNames);
    for(DWORD i=0;i<exp->NumberOfNames;++i) std::printf("Export: %s\n",base+names[i]);
    using GetFactory=IPluginFactory* (PLUGIN_API*)();
    auto get=reinterpret_cast<GetFactory>(GetProcAddress(m,"GetPluginFactory"));
    std::printf("GetPluginFactory=%s InitDll=%s ExitDll=%s\n",get?"yes":"NO",GetProcAddress(m,"InitDll")?"yes":"NO",GetProcAddress(m,"ExitDll")?"yes":"NO");
    if(!get) return 4;
    auto* f=get(); if(!f) return 5;
    PFactoryInfo info{}; auto r=f->getFactoryInfo(&info);
    std::printf("Factory result=%d vendor=%s classes=%d\n",r,info.vendor,f->countClasses());
    PClassInfo ci{}; r=f->getClassInfo(0,&ci);
    std::printf("Class result=%d name=%s category=%s\n",r,ci.name,ci.category);
    IComponent* c=nullptr;
    r=f->createInstance(ci.cid,INLINE_UID_OF(IComponent),reinterpret_cast<void**>(&c));
    std::printf("Create component=%d ptr=%p\n",r,static_cast<void*>(c));
    if(!c) { f->release(); return 6; }
    IAudioProcessor* a=nullptr; IEditController* e=nullptr;
    auto ra=c->queryInterface(INLINE_UID_OF(IAudioProcessor),reinterpret_cast<void**>(&a));
    auto re=c->queryInterface(INLINE_UID_OF(IEditController),reinterpret_cast<void**>(&e));
    std::printf("AudioProcessor=%d %s EditController=%d %s\n",ra,a?"yes":"NO",re,e?"yes":"NO");
    std::printf("Stereo output buses=%d\n",c->getBusCount(kAudio,kOutput));
    IPlugView* view=e?e->createView(ViewType::kEditor):nullptr;
    std::printf("Editor=%s\n",view?"yes":"NO");
    if(view) view->release(); if(e) e->release(); if(a) a->release(); c->release(); f->release(); FreeLibrary(m);
    return ra==0 && re==0 && view ? 0 : 7;
}
