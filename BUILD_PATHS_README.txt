Build setup
===========

- The solution keeps Win32/x86 and x64, each with Debug and Release.
- NES_SND_EMU is included as a separate static-library project.
- The main project reads local FLTK and SDL3 paths from Dependencies.props.
- Copy Dependencies.props.example to Dependencies.props in the repository root,
  then edit the three paths for your machine. Do not commit Dependencies.props.
- Expected FLTK layout: <FLTKRoot>\FL and <FLTKRoot>\build\lib\{Debug,Release}.
- Expected SDL3 layout: <SDL3Root>\include and <SDL3Root>\lib\{x86,x64}.
- SDL3.dll is copied after build from lib\x86 for Win32 or lib\x64 for x64.

Open: NES Mega Man Music Editor 1\NES Mega Man Music Editor 1.slnx
