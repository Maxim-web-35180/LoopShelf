#pragma once
#include <windows.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace shelf {
class LibraryPanel {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    LibraryPanel(HWND parent,HINSTANCE instance,const std::wstring& folder,
                 std::function<void(const std::vector<std::wstring>&)> drag);
    ~LibraryPanel();
    HWND handle() const;
    void show(bool visible);
    void refresh();
    void applyAppearance();
};
}
