#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include "library.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <cwctype>
#include <limits>
#include <map>
#include <vector>

namespace shelf {
namespace {
std::wstring leaf(const std::wstring& p) {
    auto n=p.find_last_of(L"\\/"); return n==p.npos ? p : p.substr(n+1);
}
std::wstring lower(std::wstring s) {
    if(!s.empty()) CharLowerBuffW(&s[0],static_cast<DWORD>(s.size()));
    return s;
}
std::wstring trim(std::wstring s) {
    auto a=s.find_first_not_of(L" \t\r\n\0",0,5);
    if(a==s.npos) return L"";
    auto b=s.find_last_not_of(L" \t\r\n\0",s.npos,5); return s.substr(a,b-a+1);
}
std::string utf8(const std::wstring& s) {
    if(s.empty()) return {};
    int n=WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);
    std::string r(n,'\0'); if(n) WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),&r[0],n,nullptr,nullptr); return r;
}
std::wstring wide(const char* p,size_t size) {
    while(size && p[size-1]==0) --size;
    if(!size) return {};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,p,static_cast<int>(size),nullptr,0);
    UINT cp=CP_UTF8;
    if(!n) { cp=CP_ACP; n=MultiByteToWideChar(cp,0,p,static_cast<int>(size),nullptr,0); }
    std::wstring r(n,L'\0'); if(n) MultiByteToWideChar(cp,0,p,static_cast<int>(size),&r[0],n);
    return trim(r);
}
std::wstring cachePath(const std::wstring& path) {
    wchar_t root[32768]{}; DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",root,32768);
    if(!n || n>=32768) return {};
    std::wstring dir=std::wstring(root)+L"\\LoopShelf"; CreateDirectoryW(dir.c_str(),nullptr);
    dir+=L"\\Metadata"; CreateDirectoryW(dir.c_str(),nullptr);
    uint64_t hash=14695981039346656037ull;
    for(wchar_t c:lower(path)) { hash^=uint16_t(c); hash*=1099511628211ull; }
    return dir+L"\\"+std::to_wstring(hash)+L".txt";
}
std::string escape(const std::wstring& s) {
    std::string r;
    for(char c:utf8(s)) {
        if(c=='\\') r+="\\\\";
        else if(c=='\n') r+="\\n";
        else if(c=='\r') r+="\\r";
        else r+=c;
    } return r;
}
std::wstring unescape(const std::string& s) {
    std::string r;
    for(size_t i=0;i<s.size();++i) {
        if(s[i]=='\\' && i+1<s.size()) {
            char c=s[++i]; r+=c=='n'?'\n':c=='r'?'\r':c;
        } else r+=s[i];
    } return wide(r.data(),r.size());
}
uint64_t number(const std::string& s) { return _strtoui64(s.c_str(),nullptr,10); }
std::string hexPeaks(const std::array<unsigned char,128>& peaks) {
    const char* h="0123456789abcdef"; std::string r; r.reserve(256);
    for(auto p:peaks) { r+=h[p>>4]; r+=h[p&15]; } return r;
}
int hexDigit(char c) { return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1; }
void decodePeaks(const std::string& s,std::array<unsigned char,128>& p) {
    if(s.size()!=256) return;
    for(size_t i=0;i<128;++i) {
        int a=hexDigit(s[i*2]),b=hexDigit(s[i*2+1]); if(a<0||b<0) return; p[i]=static_cast<unsigned char>(a*16+b);
    }
}
std::wstring normalizedKey(std::wstring s,bool strict) {
    s=trim(s); if(s.empty() || s.size()>40) return {};
    size_t i=0; wchar_t note=towupper(s[i++]); if(note<L'A'||note>L'G') return {};
    wchar_t accidental=0;
    if(i<s.size() && (s[i]==L'#' || s[i]==L'b' || s[i]==L'♭' || s[i]==L'♯')) {
        accidental=(s[i]==L'#'||s[i]==L'♯')?L'#':L'b'; ++i;
    }
    auto suffix=lower(trim(s.substr(i))); bool minor=false;
    if(suffix==L"m" || suffix==L"min" || suffix==L"minor" || suffix==L"-minor" || suffix==L"_minor") minor=true;
    else if(suffix.empty() || suffix==L"maj" || suffix==L"major" || suffix==L"-major" || suffix==L"_major") {}
    else return {};
    if(strict && !accidental && suffix.empty()) return {};
    std::wstring out(1,note); if(accidental) out+=accidental; if(minor) out+=L'm'; return out;
}
double bpmHint(const std::wstring& s) {
    auto l=lower(s);
    for(size_t p=0;(p=l.find(L"bpm",p))!=l.npos;++p) {
        size_t end=p; while(end && (l[end-1]==L' '||l[end-1]==L'-'||l[end-1]==L'_')) --end;
        size_t a=end; while(a && iswdigit(l[a-1])) --a;
        if(a<end && end-a<=3) { int n=_wtoi(l.substr(a,end-a).c_str()); if(n>=20&&n<=400) return n; }
        size_t b=p+3; while(b<l.size() && (l[b]==L' '||l[b]==L'-'||l[b]==L'_')) ++b;
        size_t e=b; while(e<l.size() && iswdigit(l[e])) ++e;
        if(e>b && e-b<=3) { int n=_wtoi(l.substr(b,e-b).c_str()); if(n>=20&&n<=400) return n; }
    } return 0;
}
std::wstring keyHint(const std::wstring& s) {
    // Only accept explicit key suffixes in filenames to avoid treating ordinary words as notes.
    for(size_t i=0;i<s.size();++i) {
        if(i && iswalnum(s[i-1])) continue;
        if(towupper(s[i])<L'A' || towupper(s[i])>L'G') continue;
        for(size_t len=std::min<size_t>(9,s.size()-i);len>=2;--len) {
            if(i+len<s.size() && iswalnum(s[i+len])) continue;
            auto k=normalizedKey(s.substr(i,len),true);
            if(!k.empty()) return k;
        }
    } return {};
}
uint16_t u16(const unsigned char* p) { uint16_t x; std::memcpy(&x,p,2); return x; }
uint32_t u32(const unsigned char* p) { uint32_t x; std::memcpy(&x,p,4); return x; }
bool id(const unsigned char* p,const char* s) { return std::memcmp(p,s,4)==0; }
uint32_t big32(const unsigned char* p) {
    return (uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3];
}
uint32_t sync32(const unsigned char* p) {
    return (uint32_t(p[0]&127)<<21)|(uint32_t(p[1]&127)<<14)|(uint32_t(p[2]&127)<<7)|(p[3]&127);
}
std::wstring id3Text(const unsigned char* p,size_t n,unsigned encoding) {
    if(!n) return {};
    if(encoding==0 || encoding==3) return wide(reinterpret_cast<const char*>(p),n);
    if(encoding!=1 && encoding!=2) return {};
    bool be=encoding==2; size_t i=0;
    if(n>=2 && p[0]==0xff && p[1]==0xfe) { be=false; i=2; }
    else if(n>=2 && p[0]==0xfe && p[1]==0xff) { be=true; i=2; }
    std::wstring out;
    for(;i+1<n;i+=2) {
        wchar_t c=be ? (p[i]<<8)|p[i+1] : p[i]|(p[i+1]<<8);
        if(!c) break; out+=c;
    }
    return trim(out);
}
void parseId3(const unsigned char* p,size_t n,std::map<std::string,std::wstring>& tags) {
    if(n<10 || std::memcmp(p,"ID3",3)!=0 || (p[3]!=3 && p[3]!=4) || (p[5]&0x80)) return;
    unsigned version=p[3]; size_t end=std::min(n,size_t(10)+sync32(p+6)), pos=10;
    if(p[5]&0x40) {
        if(pos+4>end) return;
        size_t ext=version==4?sync32(p+pos):size_t(big32(p+pos))+4;
        if(ext<4 || ext>end-pos) return; pos+=ext;
    }
    while(pos+10<=end && p[pos]) {
        const auto* f=p+pos; size_t len=version==4?sync32(f+4):big32(f+4); pos+=10;
        if(len>end-pos) break;
        // Skip frames with compression, encryption, or unsynchronisation flags.
        if(!(f[9] & (version==4?0x4f:0xe0)) && len>1 &&
           (id(f,"TBPM") || id(f,"TKEY") || id(f,"TIT2") || id(f,"COMM"))) {
            unsigned enc=p[pos]; size_t start=pos+1;
            if(id(f,"COMM")) {
                if(len<5) { pos+=len; continue; }
                start=pos+4; size_t unit=(enc==1 || enc==2)?2:1, limit=pos+len;
                while(start+unit<=limit) {
                    bool zero=p[start]==0 && (unit==1 || p[start+1]==0); start+=unit;
                    if(zero) break;
                }
            }
            if(start<pos+len) tags[std::string(reinterpret_cast<const char*>(f),4)]=id3Text(p+start,pos+len-start,enc);
        }
        pos+=len;
    }
}
struct Mapped {
    HANDLE file=INVALID_HANDLE_VALUE, mapping=nullptr; const unsigned char* p=nullptr; uint64_t size=0;
    explicit Mapped(const std::wstring& path) {
        file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        LARGE_INTEGER n{};
        if(file==INVALID_HANDLE_VALUE || !GetFileSizeEx(file,&n) || n.QuadPart<44) return;
        size=static_cast<uint64_t>(n.QuadPart);
        mapping=CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr);
        if(mapping) p=static_cast<const unsigned char*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,0));
    }
    ~Mapped() { if(p) UnmapViewOfFile(p); if(mapping) CloseHandle(mapping); if(file!=INVALID_HANDLE_VALUE) CloseHandle(file); }
};
struct Wave {
    const unsigned char* data=nullptr;
    uint64_t frames=0; unsigned rate=0,channels=0,bits=0,align=0,format=0;
    std::map<std::string,std::wstring> tags;
    float readChannel(uint64_t f,unsigned channel) const {
        if(f>=frames || channel>=channels) return 0;
        const auto* p=data+f*align+channel*(bits/8);
            double v=0;
            if(format==3 && bits==32) { float x; std::memcpy(&x,p,4); v=x; }
            else if(format==3 && bits==64) { double x; std::memcpy(&x,p,8); v=x; }
            else if(bits==8) v=(int(*p)-128)/128.0;
            else if(bits==16) { int16_t x; std::memcpy(&x,p,2); v=x/32768.0; }
            else if(bits==24) { int32_t x=int32_t(p[0])|(int32_t(p[1])<<8)|(int32_t(p[2])<<16); if(x&0x800000) x|=~0xffffff; v=x/8388608.0; }
            else if(bits==32) { int32_t x; std::memcpy(&x,p,4); v=x/2147483648.0; }
        return std::isfinite(v)?static_cast<float>(std::clamp(v,-1.0,1.0)):0;
    }
    float read(uint64_t f) const {
        unsigned count=std::min(channels,2u); float sum=0;
        for(unsigned c=0;c<count;++c) sum+=readChannel(f,c);
        return count?sum/count:0;
    }
};
bool parseWave(const Mapped& m,Wave& w) {
    if(!m.p || !id(m.p,"RIFF") || !id(m.p+8,"WAVE")) return false;
    uint64_t pos=12, dataBytes=0;
    while(pos+8<=m.size) {
        const auto* h=m.p+pos; uint64_t n=u32(h+4), start=pos+8;
        if(n>m.size-start) break;
        if(id(h,"fmt ") && n>=16) {
            w.format=u16(h+8); w.channels=u16(h+10); w.rate=u32(h+12); w.align=u16(h+20); w.bits=u16(h+22);
            if(w.format==0xfffe && n>=40) w.format=u16(h+32);
        } else if(id(h,"data")) { w.data=m.p+start; dataBytes=n; }
        else if(id(h,"LIST") && n>=4 && id(h+8,"INFO")) {
            uint64_t q=start+4, end=start+n;
            while(q+8<=end) {
                const auto* t=m.p+q; uint64_t len=u32(t+4);
                if(len>end-q-8) break;
                if(len<=65536) w.tags[std::string(reinterpret_cast<const char*>(t),4)]=wide(reinterpret_cast<const char*>(t+8),static_cast<size_t>(len));
                q+=8+len+(len&1);
            }
        } else if((id(h,"id3 ") || id(h,"ID3 ")) && n<=1048576) parseId3(h+8,static_cast<size_t>(n),w.tags);
        pos=start+n+(n&1);
    }
    if(!w.data || !w.rate || !w.channels || w.channels>32 || !w.align ||
       (w.format!=1 && w.format!=3) ||
       (w.format==1 && w.bits!=8 && w.bits!=16 && w.bits!=24 && w.bits!=32) ||
       (w.format==3 && w.bits!=32 && w.bits!=64) || w.align<w.channels*(w.bits/8)) return false;
    w.frames=dataBytes/w.align; return w.frames>0;
}
void fft(std::vector<std::complex<float>>& a) {
    const size_t n=a.size();
    for(size_t i=1,j=0;i<n;++i) {
        size_t bit=n>>1; for(;j&bit;bit>>=1) j^=bit; j^=bit;
        if(i<j) std::swap(a[i],a[j]);
    }
    constexpr float pi=3.14159265358979323846f;
    for(size_t len=2;len<=n;len<<=1) {
        std::complex<float> step(std::cos(-2*pi/len),std::sin(-2*pi/len));
        for(size_t i=0;i<n;i+=len) {
            std::complex<float> z(1,0);
            for(size_t j=0;j<len/2;++j) {
                auto u=a[i+j],v=a[i+j+len/2]*z;
                a[i+j]=u+v; a[i+j+len/2]=u-v; z*=step;
            }
        }
    }
}
double correlation(const std::vector<float>& x,double lag) {
    size_t i=static_cast<size_t>(lag);
    if(i<1 || i+2>=x.size()) return 0;
    double a=0,b=0,c=0;
    for(size_t j=i+1;j<x.size();++j) { a+=x[j]*x[j-i]; b+=x[j]*x[j-i-1]; c+=x[j]*x[j]; }
    return c>1e-12 ? (a+(b-a)*(lag-i))/c : 0;
}
std::wstring estimateKey(const std::array<double,12>& chroma) {
    static const double major[12]={6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88};
    static const double minor[12]={6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17};
    static const wchar_t* names[]={L"C",L"C#",L"D",L"Eb",L"E",L"F",L"F#",L"G",L"Ab",L"A",L"Bb",L"B"};
    double mean=0; for(auto v:chroma) mean+=v/12;
    double norm=0; for(auto v:chroma) norm+=(v-mean)*(v-mean);
    if(norm<1e-15) return {};
    double best=-2,second=-2; int root=-1; bool isMinor=false;
    for(int mode=0;mode<2;++mode) for(int r=0;r<12;++r) {
        auto* profile=mode?minor:major; double pm=0; for(int j=0;j<12;++j) pm+=profile[j]/12;
        double dot=0,pn=0;
        for(int j=0;j<12;++j) { double p=profile[(j-r+12)%12]-pm; dot+=(chroma[j]-mean)*p; pn+=p*p; }
        double score=dot/std::sqrt(norm*pn);
        if(score>best) { second=best; best=score; root=r; isMinor=mode!=0; }
        else if(score>second) second=score;
    }
    if(best<0.45 || best-second<0.035 || root<0) return {};
    return std::wstring(names[root])+(isMinor?L"m":L"");
}
void estimate(const Wave& w,Sample& s,const std::atomic<bool>* stop) {
    constexpr unsigned target=11025, n=2048, hop=256;
    uint64_t count=std::min<uint64_t>(static_cast<uint64_t>(s.duration*target),target*90ull);
    if(count<n) return;
    std::vector<float> mono(static_cast<size_t>(count));
    // Average each source interval before decimation to reduce aliasing.
    for(uint64_t i=0;i<count;++i) {
        if((i&8191)==0 && stop && *stop) return;
        uint64_t a=i*w.rate/target,b=(i+1)*w.rate/target;
        if(b<=a) b=a+1;
        double sum=0; for(uint64_t j=a;j<b && j<w.frames;++j) sum+=w.read(j);
        mono[static_cast<size_t>(i)]=static_cast<float>(sum/(b-a));
    }
    std::vector<float> hann(n),previous(n/2),flux;
    constexpr float pi=3.14159265358979323846f;
    for(unsigned i=0;i<n;++i) hann[i]=0.5f-0.5f*std::cos(2*pi*i/(n-1));
    std::vector<std::complex<float>> spec(n); std::array<double,12> chroma{};
    for(size_t center=0,frame=0;center<mono.size();center+=hop,++frame) {
        if((frame&31)==0 && stop && *stop) return;
        for(unsigned j=0;j<n;++j) {
            auto k=static_cast<int64_t>(center)+j-n/2;
            spec[j]=(k>=0 && static_cast<size_t>(k)<mono.size() ? mono[static_cast<size_t>(k)] : 0)*hann[j];
        }
        fft(spec);
        std::array<float,n/2> mag{};
        float onset=0;
        for(unsigned j=1;j<n/2;++j) {
            mag[j]=std::abs(spec[j]);
            float v=std::log1p(mag[j]*2);
            onset+=std::max(0.0f,v-previous[j]); previous[j]=v;
        }
        flux.push_back(frame ? onset : 0);
        if((frame&3)==0) {
            for(unsigned j=13;j<400;++j) {
                if(mag[j]<=mag[j-1] || mag[j]<mag[j+1]) continue;
                double a=std::log(mag[j-1]+1e-9),b=std::log(mag[j]+1e-9),c=std::log(mag[j+1]+1e-9);
                double den=a-2*b+c, delta=std::abs(den)>1e-9 ? 0.5*(a-c)/den : 0;
                double hz=(j+std::clamp(delta,-0.5,0.5))*target/n;
                if(hz<65 || hz>2100) continue;
                int midi=static_cast<int>(std::lround(69+12*std::log2(hz/440)));
                chroma[(midi%12+12)%12]+=std::sqrt(mag[j]);
            }
        }
    }
    if(s.keySource==Source::Missing) {
        s.key=estimateKey(chroma); if(!s.key.empty()) s.keySource=Source::Estimated;
    }
    if(s.bpmSource==Source::Missing && flux.size()>80) {
        double mean=0; for(float f:flux) mean+=f; mean/=flux.size();
        double power=0; for(auto& f:flux) { f-=static_cast<float>(mean); power+=f*f; }
        if(power>1e-6) {
            double best=0,bpm=0;
            for(double t=60;t<=200;t+=0.5) {
                double lag=60.0*target/(hop*t);
                double score=correlation(flux,lag)+0.5*correlation(flux,lag*2)+0.2*correlation(flux,lag*3);
                // A gentle preference for the central tempo range resolves half-time ties.
                score*=1.0-0.08*std::abs(std::log2(t/120.0));
                if(score>best) { best=score; bpm=t; }
            }
            if(best>0.15 && bpm>0) { s.bpm=std::round(bpm); s.bpmSource=Source::Estimated; }
        }
    }
}
}

std::wstring displayName(const std::wstring& path) {
    auto s=leaf(path); auto dot=s.find_last_of(L'.'); if(dot!=s.npos) s.resize(dot);
    auto l=lower(s);
    if(l.rfind(L"looperman-l-",0)==0) {
        size_t p=12,a=p; while(p<l.size() && iswdigit(l[p])) ++p;
        if(p>a && p<l.size() && l[p]==L'-') {
            a=++p; while(p<l.size() && iswdigit(l[p])) ++p;
            if(p>a && p<l.size() && l[p]==L'-') { s=s.substr(p+1); for(auto& c:s) if(c==L'-') c=L' '; }
        }
    }
    if(!s.empty()) s[0]=towupper(s[0]); return s.empty()?leaf(path):s;
}
std::wstring bpmText(const Sample& s,bool mark) {
    if(s.bpm<=0) return L"—";
    unsigned milli=static_cast<unsigned>(s.bpm*1000+0.5);
    std::wstring t=std::to_wstring(milli/1000);
    if(milli%1000) {
        wchar_t fraction[8]{}; swprintf(fraction,8,L"%03u",milli%1000);
        std::wstring f=fraction; while(!f.empty() && f.back()==L'0') f.pop_back();
        t+=L"."+f;
    }
    return (mark && s.bpmSource==Source::Estimated ? L"~" : L"")+t;
}
std::wstring keyText(const Sample& s,bool mark) {
    return s.key.empty()?L"—":(mark && s.keySource==Source::Estimated?L"~":L"")+s.key;
}
std::wstring normalizeKey(const std::wstring& key) { return normalizedKey(key,false); }
std::wstring durationText(double seconds) {
    if(seconds<=0) return L"—";
    auto n=static_cast<unsigned>(std::round(seconds)); wchar_t b[32]{};
    swprintf(b,32,L"%u:%02u",n/60,n%60); return b;
}
std::wstring modifiedText(uint64_t stamp) {
    if(!stamp) return L"—";
    FILETIME ft{static_cast<DWORD>(stamp),static_cast<DWORD>(stamp>>32)}; SYSTEMTIME utc{},local{};
    if(!FileTimeToSystemTime(&ft,&utc) || !SystemTimeToTzSpecificLocalTime(nullptr,&utc,&local)) return L"—";
    wchar_t b[40]{}; swprintf(b,40,L"%04u-%02u-%02u %02u:%02u",local.wYear,local.wMonth,local.wDay,local.wHour,local.wMinute); return b;
}
Sample loadCached(const std::wstring& path,Signature sig) {
    Sample s; s.path=path; s.signature=sig; s.title=displayName(path);
    auto cache=cachePath(path); if(cache.empty()) return s;
    HANDLE f=CreateFileW(cache.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE) return s;
    LARGE_INTEGER size{}; std::string bytes;
    if(GetFileSizeEx(f,&size) && size.QuadPart>0 && size.QuadPart<131072) {
        bytes.resize(static_cast<size_t>(size.QuadPart)); DWORD got=0;
        if(!ReadFile(f,&bytes[0],static_cast<DWORD>(bytes.size()),&got,nullptr)) bytes.clear(); else bytes.resize(got);
    }
    CloseHandle(f);
    std::map<std::string,std::string> kv;
    for(size_t p=0;p<bytes.size();) {
        auto e=bytes.find('\n',p); if(e==bytes.npos) e=bytes.size();
        auto eq=bytes.find('=',p); if(eq<e) kv[bytes.substr(p,eq-p)]=bytes.substr(eq+1,e-eq-1);
        p=e+1;
    }
    if(unescape(kv["path"])!=path) return s;
    s.number=number(kv["number"]);
    bool sameSig=number(kv["size"])==sig.size && number(kv["stamp"])==sig.modified;
    s.titleManual=kv["titleManual"]=="1"; s.notesManual=kv["notesManual"]=="1";
    if(sameSig || s.titleManual) s.title=unescape(kv["title"]);
    if(sameSig || s.notesManual) s.notes=unescape(kv["notes"]);
    auto bs=static_cast<Source>(std::clamp<int>(static_cast<int>(number(kv["bpmSource"])),0,3));
    auto ks=static_cast<Source>(std::clamp<int>(static_cast<int>(number(kv["keySource"])),0,3));
    if(sameSig || bs==Source::Manual) { s.bpm=number(kv["bpmMilli"])/1000.0; s.bpmSource=bs; }
    if(sameSig || ks==Source::Manual) { s.key=unescape(kv["key"]); s.keySource=ks; }
    if(sameSig) {
        s.analysed=kv["analysed"]=="1"; s.duration=number(kv["durationMs"])/1000.0;
        s.channels=static_cast<unsigned>(number(kv["channels"])); s.sampleRate=static_cast<unsigned>(number(kv["sampleRate"]));
        decodePeaks(kv["peaks"],s.peaks);
    }
    return s;
}
void saveCached(const Sample& s) {
    auto p=cachePath(s.path); if(p.empty()) return;
    std::string b="path="+escape(s.path)+"\nnumber="+std::to_string(s.number)+"\nsize="+std::to_string(s.signature.size)+"\nstamp="+std::to_string(s.signature.modified)
      +"\ntitle="+escape(s.title)+"\nnotes="+escape(s.notes)+"\nkey="+escape(s.key)
      +"\ntitleManual="+(s.titleManual?"1":"0")+"\nnotesManual="+(s.notesManual?"1":"0")
      +"\nbpmMilli="+std::to_string(static_cast<uint64_t>(std::max(0.0,s.bpm)*1000+0.5))
      +"\nbpmSource="+std::to_string(static_cast<int>(s.bpmSource))+"\nkeySource="+std::to_string(static_cast<int>(s.keySource))
      +"\ndurationMs="+std::to_string(static_cast<uint64_t>(std::max(0.0,s.duration)*1000+0.5))
      +"\nchannels="+std::to_string(s.channels)+"\nsampleRate="+std::to_string(s.sampleRate)
      +"\nanalysed="+(s.analysed?"1":"0")+"\npeaks="+hexPeaks(s.peaks)+"\n";
    auto tmp=p+L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetCurrentThreadId())+L".tmp";
    HANDLE f=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE) return;
    DWORD written=0; BOOL ok=WriteFile(f,b.data(),static_cast<DWORD>(b.size()),&written,nullptr); CloseHandle(f);
    if(ok && written==b.size()) { if(MoveFileExW(tmp.c_str(),p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return; }
    DeleteFileW(tmp.c_str());
}
uint64_t allocateSampleNumber(uint64_t minimum) {
    wchar_t root[32768]{}; DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",root,32768);
    if(!n || n>=32768) return minimum+1;
    std::wstring dir=std::wstring(root)+L"\\LoopShelf"; CreateDirectoryW(dir.c_str(),nullptr);
    auto file=dir+L"\\sample-index.ini";
    HANDLE mutex=CreateMutexW(nullptr,FALSE,L"Local\\LoopShelfSampleIndex");
    if(!mutex) return minimum+1;
    DWORD wait=WaitForSingleObject(mutex,2000);
    if(wait!=WAIT_OBJECT_0 && wait!=WAIT_ABANDONED) { CloseHandle(mutex); return minimum+1; }
    wchar_t value[32]{}; GetPrivateProfileStringW(L"Index",L"Last",L"0",value,32,file.c_str());
    uint64_t last=_wcstoui64(value,nullptr,10);
    uint64_t next=std::max(last,minimum)+1;
    auto text=std::to_wstring(next); WritePrivateProfileStringW(L"Index",L"Last",text.c_str(),file.c_str());
    ReleaseMutex(mutex); CloseHandle(mutex); return next;
}
Sample analyse(const std::wstring& path,Signature sig,const std::atomic<bool>* stop) {
    Sample s; s.path=path; s.signature=sig; s.title=displayName(path);
    Mapped m(path); Wave w;
    if(!parseWave(m,w)) { s.analysed=true; return s; }
    s.duration=static_cast<double>(w.frames)/w.rate; s.channels=w.channels; s.sampleRate=w.rate;
    auto tag=[&](const char* a,const char* b=nullptr) {
        auto i=w.tags.find(a); if(i!=w.tags.end() && !i->second.empty()) return i->second;
        if(b) { i=w.tags.find(b); if(i!=w.tags.end()) return i->second; } return std::wstring{};
    };
    auto title=tag("INAM","TIT2"); if(!title.empty()) s.title=title;
    s.notes=tag("ICMT","COMM");
    auto tempo=tag("IBPM","TBPM"); if(!tempo.empty()) {
        double v=wcstod(tempo.c_str(),nullptr); if(v>=20 && v<=400) { s.bpm=v; s.bpmSource=Source::Tag; }
    }
    if(!s.bpm) { s.bpm=bpmHint(leaf(path)); if(s.bpm) s.bpmSource=Source::Tag; }
    s.key=normalizedKey(tag("IKEY","TKEY"),false);
    if(s.key.empty()) s.key=keyHint(leaf(path));
    if(!s.key.empty()) s.keySource=Source::Tag;
    for(size_t bin=0;bin<s.peaks.size();++bin) {
        uint64_t a=w.frames*bin/s.peaks.size(),b=w.frames*(bin+1)/s.peaks.size();
        uint64_t step=std::max<uint64_t>(1,(b-a)/256); float peak=0;
        for(uint64_t i=a;i<b;i+=step) peak=std::max(peak,std::abs(w.read(i)));
        s.peaks[bin]=static_cast<unsigned char>(std::clamp(peak,0.0f,1.0f)*255);
    }
    estimate(w,s,stop); s.analysed=!(stop && *stop); return s;
}
struct PreviewPlayer::Impl {
    struct Buffer {
        WAVEHDR header{};
        std::vector<int16_t> pcm;
        bool prepared=false, queued=false;
    };
    std::unique_ptr<Mapped> file;
    Wave wave;
    HWAVEOUT output=nullptr;
    std::array<Buffer,3> buffers;
    uint64_t first=0, next=0, cursor=0;
    unsigned channels=0;
    bool running=false;
    static constexpr unsigned blockFrames=2048;

    void close() {
        running=false;
        if(output) {
            waveOutReset(output);
            for(auto& b:buffers) {
                if(b.prepared) waveOutUnprepareHeader(output,&b.header,sizeof(b.header));
                b.prepared=false; b.queued=false; b.header={};
            }
            waveOutClose(output); output=nullptr;
        }
    }
    void reset() {
        close(); file.reset(); wave=Wave{}; first=next=cursor=0; channels=0;
    }
    bool queue(Buffer& b) {
        if(next>=wave.frames) return true;
        unsigned count=static_cast<unsigned>(std::min<uint64_t>(blockFrames,wave.frames-next));
        for(unsigned i=0;i<count;++i) for(unsigned c=0;c<channels;++c) {
            // Fold additional channels into the first stereo pair for preview.
            b.pcm[i*channels+c]=static_cast<int16_t>(std::clamp(
                wave.readChannel(next+i,c)*32767.0f,-32768.0f,32767.0f));
        }
        b.header.dwBufferLength=count*channels*sizeof(int16_t);
        b.header.dwFlags &= ~WHDR_DONE;
        if(waveOutWrite(output,&b.header,sizeof(b.header))!=MMSYSERR_NOERROR) return false;
        b.queued=true; next+=count; return true;
    }
    double position() const {
        if(!wave.frames) return 0;
        uint64_t frame=cursor;
        if(output && running) {
            MMTIME t{}; t.wType=TIME_SAMPLES;
            if(waveOutGetPosition(output,&t,sizeof(t))==MMSYSERR_NOERROR) {
                if(t.wType==TIME_SAMPLES) frame=first+t.u.sample;
                else if(t.wType==TIME_MS) frame=first+uint64_t(t.u.ms)*wave.rate/1000;
            }
        }
        return double(std::min(frame,wave.frames))/double(wave.frames);
    }
};
PreviewPlayer::PreviewPlayer():impl(std::make_unique<Impl>()) {}
PreviewPlayer::~PreviewPlayer() { impl->reset(); }
void PreviewPlayer::stop() { impl->reset(); }
bool PreviewPlayer::playing() const { return impl->running; }
double PreviewPlayer::progress() const { return impl->position(); }
bool PreviewPlayer::play(const std::wstring& path,double fraction) {
    auto& p=*impl; p.reset();
    p.file=std::make_unique<Mapped>(path);
    if(!parseWave(*p.file,p.wave) || !p.wave.frames) { p.reset(); return false; }
    p.channels=std::min(p.wave.channels,2u);
    WAVEFORMATEX fmt{}; fmt.wFormatTag=WAVE_FORMAT_PCM; fmt.nChannels=static_cast<WORD>(p.channels);
    fmt.nSamplesPerSec=p.wave.rate; fmt.wBitsPerSample=16;
    fmt.nBlockAlign=fmt.nChannels*2; fmt.nAvgBytesPerSec=fmt.nSamplesPerSec*fmt.nBlockAlign;
    if(waveOutOpen(&p.output,WAVE_MAPPER,&fmt,0,0,CALLBACK_NULL)!=MMSYSERR_NOERROR) { p.reset(); return false; }
    fraction=std::clamp(fraction,0.0,1.0);
    p.first=p.next=p.cursor=std::min(p.wave.frames-1,static_cast<uint64_t>(fraction*p.wave.frames));
    for(auto& b:p.buffers) {
        b.pcm.resize(Impl::blockFrames*p.channels);
        b.header={}; b.header.lpData=reinterpret_cast<LPSTR>(b.pcm.data());
        b.header.dwBufferLength=static_cast<DWORD>(b.pcm.size()*sizeof(int16_t));
        if(waveOutPrepareHeader(p.output,&b.header,sizeof(b.header))!=MMSYSERR_NOERROR) { p.reset(); return false; }
        b.prepared=true;
        if(!p.queue(b)) { p.reset(); return false; }
    }
    p.running=true; return true;
}
void PreviewPlayer::tick() {
    auto& p=*impl; if(!p.running) return;
    bool queued=false;
    for(auto& b:p.buffers) {
        if(b.queued && (b.header.dwFlags & WHDR_DONE)) b.queued=false;
        if(!b.queued && p.next<p.wave.frames && !p.queue(b)) {
            p.cursor=static_cast<uint64_t>(p.position()*p.wave.frames); p.close(); return;
        }
        queued=queued || b.queued;
    }
    if(!queued) { p.cursor=p.wave.frames; p.close(); }
}
} // namespace shelf
