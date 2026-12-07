FEFW Plus3 Stats - Fire Emblem: Fortune's Weave, update 131072 (Obelisk Chamber)

Every level up gives +3 to all nine stats (HP, Str, Mag, Tec, Spd, Lck, Def, Res, Cha),
including stats with a 0% growth rate. Each point still goes through the game's own cap
check, so no stat goes past its limit (99, plus the class bonus). Level ups with fixed
growth turned on get the same +3.

Only real level ups are affected. Enemies and units that are generated at a level use
a different calculation and are unchanged.

Install: this folder goes in mods\ next to ObeliskChamber-launcher.exe. Run Set up.
Turn off: title screen > DLC / Mods, or rename the folder to start with "_", then Set up.

Patches (main, build ID DB93B0125F4850601D61C3EDDE012F8EB2ECFE77):
  0x6e26d0  cbz x8 -> b      always use the random level-up roll
  0x8ce800  b.lt -> nop      include 0% growth stats
  0x8ceb14  add -> mov #3    every stat gains 3
