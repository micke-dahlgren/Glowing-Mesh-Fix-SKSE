# Glowing Mesh Fix SKSE

SKSE plugin that patches lighting shader values on loaded geometry to reduce/adjust glowing mesh behavior.

## Prerequisites

- Windows with Visual Studio 2022 (Desktop development with C++)
- CMake 3.21+
- [vcpkg](https://github.com/microsoft/vcpkg)
- Skyrim SE 1.5.97 or AE up to 1.7.104 with SKSE (AE 1.7.x needs SKSE 2.3.x and the 1.7.x Address Library)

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

3. Clone CommonLibSSE-NG (alandtse fork, `ng` branch; v16.11.1 or newer is needed for Skyrim 1.7.99+):

```powershell
git clone --branch ng --recurse-submodules https://github.com/alandtse/CommonLibVR "<your path>\CommonLibSSE-NG"
```

Repository: [alandtse/CommonLibSSE-NG](https://github.com/alandtse/CommonLibVR). Since v5.0.0 it is GPL-3.0 with a modding exception, which affects how the plugin may be distributed.
The older CharmedBaryon CommonLibSSE-NG cannot load on Skyrim 1.7.99+ (no format-5 Address Library support).

4. Set `COMMONLIBSSE_NG_DIR` to your local CommonLibSSE-NG checkout:

```powershell
$env:COMMONLIBSSE_NG_DIR = "<your path>\CommonLibSSE-NG"
```

## Build the DLL

The build needs a local CommonLibSSE-NG checkout. vcpkg only provides its dependencies.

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

The generated plugin DLL is built in the preset build directory:

- `build/debug/Debug/GlowingMeshFix.dll`
- `build/release/Release/GlowingMeshFix.dll`


## Install

If you do not use the environment variables above, copy the built DLL manually to:

`<Skyrim>\Data\SKSE\Plugins\GlowingMeshFix.dll`

For debugging, also copy the `.pdb` file next to the DLL.

