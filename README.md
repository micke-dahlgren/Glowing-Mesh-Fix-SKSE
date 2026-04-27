# Glowing Mesh Fix SKSE

SKSE plugin that patches lighting shader values on loaded geometry to reduce/adjust glowing mesh behavior.

## Prerequisites

- Windows with Visual Studio 2022 (Desktop development with C++)
- CMake 3.21+
- [vcpkg](https://github.com/microsoft/vcpkg)
- Skyrim SE/AE with SKSE (for runtime testing)

## One-time setup

1. Clone/bootstrap vcpkg (if not already done):

```powershell
git clone https://github.com/microsoft/vcpkg "$env:USERPROFILE\vcpkg"
& "$env:USERPROFILE\vcpkg\bootstrap-vcpkg.bat"
```

2. Set `VCPKG_ROOT` so CMake can use the project toolchain preset:

```powershell
$env:VCPKG_ROOT = "$env:USERPROFILE\vcpkg"
```

Optional: make `VCPKG_ROOT` persistent:

```powershell
setx VCPKG_ROOT "$env:USERPROFILE\vcpkg"
```

3. Clone CommonLibSSE-NG:

```powershell
git clone https://github.com/CharmedBaryon/CommonLibSSE-NG "<your path>\CommonLibSSE-NG"
```

Repository: [CommonLibSSE-NG](https://github.com/CharmedBaryon/CommonLibSSE-NG)

4. Set `COMMONLIBSSE_NG_DIR` to your local CommonLibSSE-NG checkout:

```powershell
$env:COMMONLIBSSE_NG_DIR = "<your path>\CommonLibSSE-NG"
```

## Build the DLL

This project supports two ways to provide CommonLibSSE:

- local checkout (recommended if you already cloned `CommonLibSSE-NG`)
- vcpkg package install (if your configured registry provides `CommonLibSSE`)

### Use your local CommonLibSSE-NG clone

Set the environment variable to your existing checkout:

```powershell
$env:COMMONLIBSSE_NG_DIR = "<your path>\CommonLibSSE-NG"
```

Then configure/build normally (project root):

```powershell
cmake --preset debug
cmake --build --preset debug
```

or

```powershell
cmake --preset release
cmake --build --preset release
```

If you previously configured and got dependency errors, clear old configure state first:

```powershell
Remove-Item -Recurse -Force .\build\debug -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force .\build\release -ErrorAction SilentlyContinue
```

### Build with vcpkg-provided CommonLibSSE (optional)

From the project root (`Glowing Mesh Fix SKSE`):

### Debug build

```powershell
cmake --preset debug
cmake --build --preset debug
```

### Release build

```powershell
cmake --preset release
cmake --build --preset release
```

The generated plugin DLL is built in the preset build directory:

- `build/debug/Debug/GlowingMeshFix.dll`
- `build/release/Release/GlowingMeshFix.dll`

## Automatic copy to Skyrim Data folder (optional)

The CMake project automatically copies the built DLL (and PDB when available) after build if one of these environment variables is set:

- `SKYRIM_MODS_FOLDER` -> copies to  
  `%SKYRIM_MODS_FOLDER%/GlowingMeshFix/SKSE/Plugins`
- otherwise `SKYRIM_FOLDER` (must contain `Data`) -> copies to  
  `%SKYRIM_FOLDER%/Data/SKSE/Plugins`

Example:

```powershell
$env:SKYRIM_FOLDER = "D:\Games\Skyrim Special Edition"
cmake --preset release
cmake --build --preset release
```

## Manual install

If you do not use the environment variables above, copy the built DLL manually to:

`<Skyrim>\Data\SKSE\Plugins\GlowingMeshFix.dll`

For debugging, also copy the `.pdb` file next to the DLL.

## Compile Papyrus scripts

This repo includes Papyrus source files in `scripts/source`:

- `GlowingMeshFix_Native.psc` (native function declarations)
- `GlowingMeshFix_MCM.psc` (SkyUI MCM menu script)

Use the included helper script:

```powershell
.\scripts\compile-papyrus.ps1 `
  -PapyrusCompilerPath "<path to PapyrusCompiler.exe>" `
  -SkyrimDataPath "<path to Skyrim>\Data" `
  -SkyUISourcePath "<path to SkyUI>\Scripts\Source"
```

Example output location:

- `scripts/compiled/GlowingMeshFix_Native.pex`
- `scripts/compiled/GlowingMeshFix_MCM.pex`

Copy the `.pex` files to your mod at:

`<your mod>\Data\Scripts`

## Create the MCM quest (Creation Kit)

In your new plugin/mod (ESP/ESL):

1. Create a new Quest (for example `GlowingMeshFix_MCMQuest`).
2. Set **Start Game Enabled** = true and **Run Once** = true.
3. On the quest scripts tab, add script `GlowingMeshFix_MCM`.
4. Save and load the game (or start a new game) so SkyUI registers the menu.

Required files in your mod package:

- `Data/SKSE/Plugins/GlowingMeshFix.dll`
- `Data/Scripts/GlowingMeshFix_Native.pex`
- `Data/Scripts/GlowingMeshFix_MCM.pex`
- your quest/plugin file (ESP/ESL) with `GlowingMeshFix_MCM` attached
