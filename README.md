# Fire Emblem: Fortune's Weave — Obelisk Chamber mods + in-game editor

Gameplay patches and an in-game editor for **Fire Emblem: Fortune's Weave** on the **Obelisk Chamber** PC recompilation (Windows).

> **Only update 131072 of the game is supported** (main build ID `DB93B0125F4850601D61C3EDDE012F8EB2ECFE77`).
> The code mods check the game's code when they load: on another version they turn themselves off and say so in
> `ObeliskChamber.log`. The patches are tied to that build ID.
> No game files are included — you need your own legally dumped copy.

## What's in it

### Code mods (no Set up needed)
| Mod | What it does |
|---|---|
| **FEFW Editor** | An editor inside the game (F8 > Mods > FEFW Editor) and the same editor as a page in your browser (`http://127.0.0.1:8787`, this PC only). See below. |
| **FEFW Stat Cap** | Speed and Dex limit 200 instead of 99 for your units (both the class and the character limit). The class modifier still applies. Enemies keep 99. Stats grow past 99 through level ups. |
| **FEFW Move Bonus** | In a battle, put the cursor on one of your units and press **F7**: it gets +5 Move until the phase ends. One unit at a time. The key and the bonus (1–20) are set in `fefw_move.ini`. |

### Patches (need Set up)
| Mod | What it does |
|---|---|
| **FEFW Plus3 Stats** | Every level up gives +3 to all nine stats, also stats with a 0% growth rate. Still never past a stat's cap. Enemies are unchanged. |
| **FEFW EXP x15** | Unit EXP ×15, no penalty for enemies below your level and none for your own level (the early-level bonus and the bonus for stronger enemies stay). |
| **FEFW Class EXP x100** | Class EXP ×100. Each class's maximum still applies; mastery abilities are still learned. |
| **FEFW Weapon EXP x100** | Weapon and skill rank EXP ×100 (all 13 tracks). The rank caps still apply; rank-up skills are still learned. |
| **FEFW Renown x10** | Renown gains ×10 (losses unchanged; the renown cap still applies). |
| **FEFW Support x5** | Support point gains ×5 (losses unchanged; the game's support limits still apply). |

Each mod is a folder of its own, with its own README. Use any of them together, or only the ones you want.

### The editor
Every change goes through the game's own code where the game has it (its EXP, level-up, inventory, convoy, class change, ride
pool and support functions), so the game's own limits apply. Nothing is written to your save until you save in the game.
- **Units:** levels and EXP (real level-ups with the game's stat roll), class EXP, the 13 skill ranks, and stats set directly up to each stat's cap.
- **Items and convoy:** give any item, repair, send to the convoy, delete; add to the convoy (one item or a whole category), take out.
- **Abilities and class:** equip and take off abilities and combat arts (the game's slot limits), change class (only to classes the game's class change menu would offer), and **Qualify** for a class as passing its trial would (Divine classes and Dancer use up their one item, as the trial does).
- **Mounts:** give a unit in a mounted class another of the army's mounts, or a new animal of the kind its class rides. No Stable needed.
- **Supports:** add support points between your units, up to the next level or the top level (Lv 5).
- **Free time:** turn the clock back (1 hour, one time of day, 1 day).
- **Gold:** 0 to 9,999,999.
- **Pictures (web page):** each unit's face (the one the game itself shows, story variants included), class sprites, item, ability and mount icons, skill rank icons and rank letters — read from *your* copy of the game while it runs. None of the game's pictures are in this download, and the editor never saves them anywhere.

Abilities, classes, stats, mounts and supports can't be changed during a battle (between battles they can).

## Requirements
- Windows with [Obelisk Chamber](https://github.com/xinthefreefallxai/ObeliskChamber) 0.3.1 or newer (made with 0.3.2, mod API v5; 0.3.4 and newer use v6, which keeps v5 mods working)
- Fire Emblem: Fortune's Weave with **update 131072**, set up in Obelisk Chamber

## Install
1. Download the latest zip from **Releases** and extract it.
2. Copy the folders inside its `mods` folder into the `mods` folder next to `ObeliskChamber-launcher.exe` (only the ones you want).
3. If you copied any of the patches (Plus3 Stats, the EXP, Renown and Support mods), run **Set up** in the launcher. They change the game's code, so they only take effect after Set up. The code mods don't need it.
4. Start the game. The code mods appear in F8 > Mods.

**Turn a mod off:** switch it off on the launcher's Mods page, or rename its folder to start with `_` (like `_FEFW Renown x10`). For a patch, run Set up again.

**Back up your save before editing.** It is the `save` folder next to the launcher.

## Notes
- Don't combine these patches with other mods that change the same gains (EXP, class EXP, rank EXP, renown, supports): each README names the ones it clashes with.
- The editor's buttons are not multiplied by the EXP or support patches: they add what they say.
- The web editor only listens on your own PC (`127.0.0.1`) and needs the game running. After installing a new editor version, restart the game (the pictures need the editor loaded from the start).
- With stats over 99 (Stat Cap or the editor), turning Stat Cap off holds them at the normal cap again until it is back on.

## Source
`src/` has the source of the three code mods; `src/BUILD.md` says how to build them. The patches are the `.pchtxt` files themselves.

## License
MIT — see [LICENSE](LICENSE). `src/editor/third_party/bcdec.h` is [bcdec](https://github.com/iOrange/bcdec) by Sergii Kudlai (MIT or Unlicense, see the end of that file). Fire Emblem is a trademark of Nintendo / Intelligent Systems; this project is not affiliated with them, nor with Obelisk Chamber.
