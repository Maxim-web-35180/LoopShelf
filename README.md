# LoopShelf

LoopShelf is a Windows VST3 sample browser and library for FL Studio and other VST3 hosts. Browse sample websites inside the plugin, collect downloaded WAV files in one local library, and drag them into your DAW.

[Русская версия](README-RU.md)

## Features

- Embedded Looperman and BandLab Sounds tabs using Microsoft Edge WebView2.
- Add and remove your own website tabs using the **+** button.
- Import WAV files, preview samples, and drag one or multiple selected samples into the Playlist or a sampler. Use Ctrl, Shift, or Ctrl+A to select rows.
- Sort the library by persistent sample number, name, BPM, musical key, duration, modification date, or notes.
- Preview a sample from any position by clicking or dragging its waveform. Preview audio uses the Windows output device.
- Browser tabs retain their pages and filters when the editor closes and reopens during the plugin instance's lifetime.
- View BPM and key from WAV metadata or audio analysis. Estimated values are marked with `~`.
- Remove one selected sample through the Windows Recycle Bin after confirmation.
- Switch between English and Russian and choose an interface colour.

Website availability, downloads, account requirements, and licensing are controlled by each website. Use samples according to their respective terms. LoopShelf does not include or redistribute sample audio.

## Install

1. Download `dist/LoopShelf-v0.8-Windows-x64.zip` and extract it.
2. Close your DAW and copy the `LoopShelf.vst3` folder into `C:\Program Files\Common Files\VST3\` or your configured VST3 folder.
3. Open FL Studio and scan for plugins if needed.

The embedded browser requires Microsoft Edge WebView2 Runtime. If a site does not support embedded sign-in, use **Open in browser** and import the downloaded WAV using **Import WAV**.

## Build

The project targets Windows x64 and uses C++17, Win32, VST3 interfaces, and WebView2. The required headers and WebView2 loader are included under `vendor`.

Install an LLVM/MinGW x64 toolchain with `clang++`, then run PowerShell from the repository root.

```powershell
./build.ps1 -Compiler 'C:\path\to\clang++.exe'
```

The default compiler path points to the Windhawk LLVM installation. The script creates `build/LoopShelf.vst3` with the loader next to the plugin binary.

## Project layout

- `src/` contains the plugin, library, UI, site manager, and existing development harnesses.
- `vendor/` contains the VST3 interfaces and WebView2 SDK files and notices.
- `dist/` contains the Windows x64 distribution.

Samples, browser data, settings, and metadata are stored under `%LOCALAPPDATA%\LoopShelf` at runtime.

## Third-party components

See the license and notice files in `vendor/` and `vendor/pluginterfaces/`. VST and VST3 are trademarks of Steinberg Media Technologies GmbH. FL Studio, Looperman, BandLab, and Microsoft are the property of their respective owners.
