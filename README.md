# NES Mega Man Music Editor

A Windows desktop music editor project for NES / Mega Man-style music data.
The repository contains the application source code and the separate
`NES_SND_EMU` static-library project.

## Included

- Main application source and Visual Studio project files.
- `NES_SND_EMU` source code, license, and standalone static-library project.
- Visual Studio solution with **Win32 (x86)** and **x64**, each supporting
  **Debug** and **Release**.
- A local dependency configuration template.

## Build requirements

- Windows and Visual Studio with the MSVC **v145** toolset and Windows SDK.
- C++20 support.
- FLTK **1.4.5**, built as static libraries for both x86 and x64.
- SDL3 development files for both x86 and x64, including `SDL3.lib` and the
  matching runtime `SDL3.dll`.

FLTK and SDL3 are external dependencies and are not bundled in this repository.
Obtain them from their official projects:

- FLTK: https://www.fltk.org/
- SDL: https://github.com/libsdl-org/SDL

## Configure dependency paths

1. Copy `Dependencies.props.example` to `Dependencies.props` in the repository
   root (the same directory as this README).
2. Edit `FLTKRoot` for Win32 and x64, and edit `SDL3Root` to point to your SDL3
   installation root.
3. Ensure the FLTK static libraries are present under each FLTK root's
   `build/lib/Debug` and `build/lib/Release` directories.
4. Ensure SDL3 has this layout:

   ```text
   <SDL3Root>/include/
   <SDL3Root>/lib/x86/SDL3.lib
   <SDL3Root>/lib/x86/SDL3.dll
   <SDL3Root>/lib/x64/SDL3.lib
   <SDL3Root>/lib/x64/SDL3.dll
   ```

`Dependencies.props` contains machine-specific paths and is intentionally
ignored by Git. Do not commit it.

## Open and build

Open the solution:

`NES Mega Man Music Editor 1/NES Mega Man Music Editor 1.slnx`

Choose one of the four configurations:

- Debug | Win32
- Release | Win32
- Debug | x64
- Release | x64

Build the solution. The main application project copies the matching SDL3.dll
into its output directory after a successful build.

## Runtime

The SDL3 runtime DLL must be present beside the generated executable. The
post-build step performs this copy automatically from the configured SDL3
installation.

## AI Contributions

ChatGPT (OpenAI) was used as an AI assistant during the development workflow
to help with technical discussions, troubleshooting, and project documentation.
The project maintainer is responsible for reviewing, validating, and deciding
whether to accept any AI-assisted suggestions or changes.

## Third-party licensing

See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) and the license file
inside `NES_SND_EMU/`. The application source's own license is not declared
here; do not assume the NES_SND_EMU license automatically applies to the
whole application.
