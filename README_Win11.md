# ZMatrix (Win11 / Visual Studio 2026) – Modernized Build

This folder contains a **Visual Studio 2026** solution that builds ZMatrix for **Windows 11 (x64)**.

Tooling target:
- **MSVC toolset:** v145 (Visual Studio 2026)

## What was modernized

### 1) Desktop window discovery (Win10/11)
The original code assumed the desktop `SHELLDLL_DefView` lived directly under `Progman`.
On Windows 10/11 it is commonly hosted under a `WorkerW` window.

The startup logic was updated to:
- Find `Progman` (no title dependency).
- Enumerate top-level windows to locate `SHELLDLL_DefView` and the icon list view.
- Prefer a `WorkerW` host **behind** the icons (when present) so the render surface can span the
  **virtual screen** (multi-monitor) while remaining behind desktop icons.

Multi-monitor support is enabled by default by measuring `SM_CXVIRTUALSCREEN/SM_CYVIRTUALSCREEN`
and positioning the render window to cover the full virtual desktop.

### 2) Removed COM activation requirement for `zsMatrix`
The original code created the renderer via `CoCreateInstanceEx(CLSID_ZSMATRIX, ...)`, which requires
COM registration (often admin rights) on modern Windows.

This solution builds the renderer as a **static library** (`zsMatrixLib`) and instantiates it directly (`new zsMatrix(...)`).

### 3) Configuration is built into the EXE (no Config.dll)
The original project shipped a Borland C++ Builder configuration UI DLL.
That dependency was removed entirely.

This modern build keeps the same INI-style `.cfg` format, but implements:
- `LoadConfig(...)` / `SaveConfig(...)` directly in `ZMatrix.exe`.
- A minimal in-app config flow that opens the config file for editing and reloads it.

### 4) Removed deprecated Active Desktop / IE desktop plumbing
Older Windows versions supported “Active Desktop” content hosted by an `Internet Explorer_Server` window.
Windows 11 uses DWM composition and does not rely on that model.

This build removes the Active Desktop special-cases and captures the desktop background off-screen via `PaintDesktop(...)`.

### 5) Screen saver registry integration updated for Win11
The legacy code assumed an 8.3 short-name screen saver installed in `%WINDIR%`.
This build resolves `ZMatrixSS.scr` **next to the running `ZMatrix.exe`** (the build output folder) and uses that full path when temporarily setting the screen saver.

### 6) Cleaned up legacy CRT suppression
The projects no longer rely on `_CRT_SECURE_NO_WARNINGS`; unsafe string operations were replaced with bounds-checked variants.

## Projects in the solution

- **ZMatrix** – main app (`ZMatrix.exe`)
- **zsMatrixLib** – renderer library (`zsMatrixLib.lib`)
- **ScreenSaver** – screensaver binary (`ZMatrixSS.scr`)


## Build instructions

1. Open `ZMatrixWin11.sln` in Visual Studio 2026.
2. Select `x64` + `Release` (or Debug).
3. Build Solution.

Outputs are placed in:

`bin\Release\`

The build copies these required runtime files automatically:
- `default.cfg`
- `ZMatrixSS.ini`

## Configuration files

ZMatrix uses these files:

- Main config:
  - `%APPDATA%\.ZMatrix\ZMatrix.cfg`
- Screen saver config:
  - `%APPDATA%\.ZMatrix\ZMatrixScreenSaver.cfg`

If `ZMatrix.cfg` does not exist, the main app will copy `default.cfg` to create it.

## Notes / tradeoffs

- The configuration UI is intentionally minimal. The primary workflow is **edit the `.cfg` files directly**.
- Desktop monitoring uses a WinEvent hook (`SetWinEventHook`, out-of-context) instead of a DLL-injection hook.
- Screen saver exit is detected via `GetLastInputInfo()` polling (no system-wide mouse hooks).
