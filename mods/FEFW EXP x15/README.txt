FEFW EXP x15 (v2) - Fire Emblem: Fortune's Weave, update 131072 (Obelisk Chamber)

1. Unit EXP x15. Applied to the final EXP amount, so it is a true x15 for kills,
   the EXP for hits that don't kill, kill bonuses, the battle forecast and world-map EXP.
2. No level-difference penalty. Enemies below your level count as your level
   (normally 4 levels below gives 20%, 5+ levels below only 1%). Stronger enemies still
   give their bonus: +10% per level above you, up to 300%.
3. No own-level penalty. Your own level never lowers EXP (normally 83% at Lv46 and
   56% at Lv99). The early-level bonus stays (up to 150% at Lv1).

Example (run in an emulator on the game's own code): a Lv46 unit kills a normal enemy
with a base EXP of 30.      normal game -> this mod
    enemy Lv40:              1 EXP  ->  450 EXP
    enemy Lv46:             25 EXP  ->  450 EXP
    enemy Lv50:             35 EXP  ->  630 EXP

Not changed: class / mastery EXP, weapon ranks, supports, staff / support EXP tables.

Install: this folder goes in mods\ next to ObeliskChamber-launcher.exe. Run Set up.
Turn off: title screen > DLC / Mods, or rename the folder to start with "_", then Set up.
Do not use together with "FEFW Level Every Battle" (both use the same spot after the game's code).

Patches (main, build ID DB93B0125F4850601D61C3EDDE012F8EB2ECFE77):
  0x7e0414   b 0x7e041c  -> b 0x1a45300   table lookup: EID_レベル差補正 / EID_自レベル補正 never under 100
  0x804eb8   mov w0, w20 -> b 0x1a45334   final EXP of the packed EXP record: x15
  0x1a45300  84 bytes (code cave)        the two blocks above
