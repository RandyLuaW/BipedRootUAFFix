# Building Biped Root UAF CTD Fix

## Prerequisites

| Component | Notes |
|---|---|
| Visual Studio 2022 | Desktop C++ workload, MSVC v143 toolset (x64) |
| CMake | 3.21 or newer |
| [CommonLibSSE-NG](https://github.com/CharmedBaryon/CommonLibSSE-NG) | Built and installed with Skyrim SE enabled (`ENABLE_SKYRIM_SE=ON`, static CRT `/MT`) |
| [spdlog](https://github.com/gabime/spdlog) | Built with static CRT (`/MT`), consumed by CommonLibSSE-NG |
| [rapidcsv](https://github.com/d99kris/rapidcsv) | Header-only, required when configuring CommonLibSSE-NG |

> This v1.0.0 release targets **Skyrim SE 1.5.97** exclusively (`SKSE::StructCompatibility::Dependent`, Address Library format 1). Do not enable AE/VR offsets without independently verifying the corresponding function IDs and call-site byte patterns on target binaries.

## Step 1 — Build and install CommonLibSSE-NG (SE)

```powershell
cmake -B build -S . `
  -DENABLE_SKYRIM_SE=ON -DENABLE_SKYRIM_AE=OFF -DENABLE_SKYRIM_VR=OFF `
  -DBUILD_TESTS=OFF `
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded `
  -DCMAKE_PREFIX_PATH="<path-to-spdlog-install>" `
  -DRAPIDCSV_INCLUDE_DIRS="<path-to-rapidcsv>/src" `
  -DCMAKE_INSTALL_PREFIX="<path-to-clib-install>" `
  -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target install
```

If `CommonLibSSE.cmake` is omitted by the install target, copy it from the CommonLibSSE-NG `cmake/` directory into `<path-to-clib-install>/lib/cmake/CommonLibSSE/`.

## Step 2 — Build BipedRootUAFFix

```powershell
cmake -B build -S . `
  -DCMAKE_PREFIX_PATH="<path-to-clib-install>;<path-to-spdlog-install>" `
  -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The output binary is `build/Release/BipedRootUAFFix.dll`.

## Step 3 — Verify the built DLL

Confirm before installing or packaging:

- Architecture: `x64` (`Machine == 0x8664`)
- Exports: `SKSEPlugin_Load`, `SKSEPlugin_Query`, `SKSEPlugin_Version`
- Imports: Windows system DLLs only (`kernel32.dll`, `user32.dll`, `ole32.dll`, `version.dll`, `shell32.dll`) — no `MSVCP140.dll` or `VCRUNTIME140.dll` (static CRT `/MT`)
- `DllCharacteristics`: `0x160`

## Packaging (FOMOD)

The FOMOD archive layout places `fomod/` at the zip root with POSIX `/` separators and no UTF-8 BOM in XML files:

```text
<archive-root>/
├─ fomod/
│  ├─ info.xml
│  └─ ModuleConfig.xml
├─ dll_se1597/SKSE/Plugins/BipedRootUAFFix.dll
├─ preset_standard/SKSE/Plugins/BipedRootUAFFix.ini
├─ preset_diag/SKSE/Plugins/BipedRootUAFFix.ini
├─ licenses/BipedRootUAFFix/{LICENSE.txt, NOTICE.txt, THIRD-PARTY-NOTICES.txt}
└─ readme/BipedRootUAFFix-README.txt
```
