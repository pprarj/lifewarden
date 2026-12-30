# Building Lifewarden

This repository holds source only. Building it produces the files a release
archive carries; it does not produce an installed mod on its own.

## Papyrus

`Scripts/Source/*.psc` compiles with the Papyrus compiler that ships with the
Creation Kit. Besides this repository's source folder, the compiler needs the
script sources of everything these scripts extend or call, and none of them are
redistributable here:

| Import | Why |
|---|---|
| `<this repo>\Scripts\Source` | this project's scripts |
| `<Skyrim>\Data\Scripts\Source` or `<Skyrim>\Data\Source\Scripts` | vanilla and SKSE script sources |
| `<SkyUI sources>\Scripts\Source` | `SKI_ConfigBase`, which the mod menu extends |
| `<Lodestone>\Scripts\Source` | `Lodestone.psc`, the framework the scripts call for the group and the talents |

```
PapyrusCompiler.exe <script or folder> ^
  -f="TESV_Papyrus_Flags.flg" ^
  -i="<import 1>;<import 2>;..." ^
  -o="<where you want the .pex>"
```

**The game paths differ between installs**, which is why they are written as
placeholders rather than committed as a script. The Creation Kit puts the
vanilla sources in one of the two game folders above depending on how it was
installed - check which one exists. The list is order-independent and the
separator is `;`.

## The SKSE plugin

`plugin-skse/` builds `Lifewarden.dll`, one DLL for SE 1.6.1170 and AE 1.7.x
(Address Library, format 5). It needs:

- Visual Studio 2022 with the C++ workload, CMake 3.21 or newer;
- vcpkg (set `VCPKG_ROOT`); the packages come from `vcpkg.json`;
- CommonLibSSE-NG, which is the git submodule `extern/commonlibsse-ng`
  (`git submodule update --init --recursive`).

```
cd plugin-skse
cmake --preset vs2022-windows
cmake --build build --config Release
```

After each build the DLL is copied to `SKSE/Plugins/` two levels above
`plugin-skse/`, so a clone laid out as a mod folder deploys itself. Pass
`-DLFW_OUTPUT_FOLDER=<folder>` to configure to deploy elsewhere, or an empty
value to skip the copy. The pose bank in `data/` is embedded in the DLL.

The pure parts (the clock, pose sampling, the bone mask and the one-cast-at-a-time
rule) include no game header: `src/Touch/Timeline.h`, `src/Pose/PoseBank.h` and
`src/Pose/OutputBlock.h` compile with any C++20 compiler.
