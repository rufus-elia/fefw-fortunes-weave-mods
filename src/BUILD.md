# Building the code mods

The three DLLs (`FEFW Editor`, `FEFW Stat Cap`, `FEFW Move Bonus`) are Obelisk Chamber code mods (mod API v5, works with v6).
The downloads already contain them built; this is only needed to change them.

You need:
- Obelisk Chamber's source for the mod API header: `runtime/include/nxrt/mod_api.h` and `recomp/include/nxrecomp/`.
- A C compiler for Windows x64. These were built with zig's clang (`pip install ziglang`), which works from Windows or Linux.
- `names.h`, the English names the editor and Move Bonus show. It is made from your own game files (it is not in this repo):

```
pip install zstandard
python src/editor/gen_names.py <your dump>/romfs src/editor/names.h
```

(`<your dump>/romfs` is the update's RomFS with `Msg/USen/Person.msbt.zst`, `Job`, `Item` and `Skill`; Obelisk Chamber's
`nup_dump\updates\131072\romfs` works.)

Build (from the repo root; `OC` = the Obelisk Chamber source folder):

```
python -m ziglang cc -target x86_64-windows-gnu -O2 -shared -o fefw_editor.dll  src/editor/fefw_editor.c -I$OC/runtime/include -I$OC/recomp/include -lws2_32 -lshell32
python -m ziglang cc -target x86_64-windows-gnu -O2 -shared -o fefw_statcap.dll src/statcap/fefw_statcap.c -I$OC/runtime/include -I$OC/recomp/include
python -m ziglang cc -target x86_64-windows-gnu -O2 -shared -o fefw_move.dll    src/movebonus/fefw_move.c -I src/editor -I$OC/runtime/include -I$OC/recomp/include
```

The editor serves `web/index.html` from its mod folder, so the web page is the file in `mods/FEFW Editor/web/`.

`src/editor/art.inc` (the pictures: it reads the game's texture archives as the game loads them, through the mod API's
`edit_file`, without changing them) uses `src/editor/third_party/bcdec.h` ([bcdec](https://github.com/iOrange/bcdec), MIT or
Unlicense) to decode the BC7 textures. Both are included by `fefw_editor.c`; nothing else is needed.

Every game address is checked against the game's code when the mod loads: on another game version a mod (or one part of the
editor) turns itself off and says so in `ObeliskChamber.log` instead of running.

The `.pchtxt` patches in `mods/` are plain text: each line is an address in the game's main and the bytes written there.
