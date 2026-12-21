#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <memory>

namespace shelf {
enum class Source : int { Missing=0, Tag=1, Estimated=2, Manual=3 };
struct Signature {
    uint64_t size=0, modified=0;
    bool operator==(const Signature& b) const { return size==b.size && modified==b.modified; }
    bool operator!=(const Signature& b) const { return !(*this==b); }
};
struct Sample {
    std::wstring path, title, key, notes;
    uint64_t number=0;
    Signature signature;
    double bpm=0, duration=0;
    unsigned channels=0, sampleRate=0;
    Source bpmSource=Source::Missing, keySource=Source::Missing;
    bool titleManual=false, notesManual=false, analysed=false;
    std::array<unsigned char,128> peaks{};
};
std::wstring displayName(const std::wstring& path);
std::wstring bpmText(const Sample& s, bool markEstimate=true);
std::wstring keyText(const Sample& s, bool markEstimate=true);
std::wstring normalizeKey(const std::wstring& key);
std::wstring durationText(double seconds);
std::wstring modifiedText(uint64_t fileTime);
Sample loadCached(const std::wstring& path, Signature signature);
void saveCached(const Sample& sample);
uint64_t allocateSampleNumber(uint64_t minimum);
Sample analyse(const std::wstring& path, Signature signature, const std::atomic<bool>* stop=nullptr);
class PreviewPlayer {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    PreviewPlayer();
    ~PreviewPlayer();
    bool play(const std::wstring& path,double fraction);
    void stop();
    void tick();
    bool playing() const;
    double progress() const;
};
}
