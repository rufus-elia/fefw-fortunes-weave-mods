FEFW Editor 2.6.1 - in-game editor for Fire Emblem: Fortune's Weave (update 131072) on Obelisk Chamber 0.3.1 or newer
===========================================================================================================

Open it in game: press F8 (the overlay's Mods window) or the menu's Mods tab, then unfold "FEFW Editor".
No Set up / rebuild needed: it is a code mod DLL (exefs\fefw_editor.dll) with no hook sites.

Pictures on the web page (new in 2.6)
  The web page shows the game's own pictures: each unit's face (in the roster, the unit's header and the support list),
  its class sprite in the army's blue, item icons (unit items, convoy, item search), ability and combat art icons, mount
  icons, and the game's skill rank icons and rank letters (E, E+ ... S+) for all 13 ranks (2.6.1).
  - They come from your own game's files, read from memory as the game loads them (with any texture mod you have
    installed). Nothing is copied into this folder or saved anywhere, and the pictures are never in the mod's download.
  - Faces are the ones the game itself would show right now, story variants included (its own face lookup is asked).
    A few characters' portraits are drawn a different way in the game (the main character's, for one); they keep the
    letter avatar.
  - Needs a game restart after installing 2.6 (the editor has to be loaded when the game starts reading its files).
    If the game's code differs, each kind of picture turns itself off (a line in the log) and the page shows the letters.

Supports (new in 2.5)
  Units > (unit) > Supports, and "Supports" on the web page under the unit: the unit's supports with the other listed units,
  each with its Support Lv (1 to 5) and support points (Lv 2 at 400, Lv 3 at 1,400, Lv 4 at 2,400, Lv 5 at 3,200).
  - "+100" (on the web page: the "Support points" amount), "Next level", "Top" (Lv 5), and "All: next level" / "All: top level"
    for all of the unit's supports ("All: top level" asks first). Under "All listed units" (web: "Everyone in the army"):
    every support between two listed units +1 level, or to the top level (asks first).
  - Points are added through the game's own function, the one every battle, gift, meal and training uses, so the game's own
    limits apply. Sometimes the game holds a support at its current level ("held for now"): then it rises no further, from
    battles either, and the editor cannot raise it either; points up to the next level still count.
  - With FEFW Support x5 (or another multiplier) installed, the editor still adds exactly what the button says.
  - Support conversations are not marked as seen: watch them in the game as usual once the level allows.
  - Not during a battle. Load an older save to undo.

Stats (new in 2.4)
  Units > (unit) > Stats, and "Stats" on the web page under the unit: the 9 stats (HP, Str, Mag, Dex, Spd, Lck, Def, Res,
  Cha) without equipment and skill bonuses, each with its cap. -10 / -1 / +1 / +10, Max, "All stats to their cap", and on the
  web page a box to type an exact value. The cap is the game's own for that unit and class (99 + the class modifier); with
  FEFW Stat Cap installed, Speed and Dex go to 200. The editor changes what the unit's level ups added (the field the game's
  own level up writes), so nothing else about the unit changes. Raising max HP raises current HP by the same amount, as a
  level up does. Not during a battle. Load an older save to undo.

Mounts (new in 2.3)
  Units > (unit) > Mount, and the same on the web page under the unit. For a unit in a mounted class (it rides a horse, an
  Ornius, a pegasus, a Bau or an elephant, by class):
  - "The army's free mounts": the army's mounts of that kind nobody rides. "Ride" uses the game's own equip (the same as the
    mount menu); the current mount goes back to the army.
  - "A new mount": any regular animal of that kind (Dark Pegasus, Black Magonius, Monoceros, ...). "Get" asks once more, then
    makes a fresh one (bond level 1, as if caught) and the game adds it to the army's mounts and the unit rides it. The old
    mount stays with the army. Rocinan and Bucephalus (unique) and the plain class defaults are not offered.
  - No Stable needed: the army's mounts are kept by the game on every route; the Stable is only its menu.
  - The game's limit is 200 mounts. Not for guests, not during a battle, not in a temporary class.

Qualify for a class (new in 2.2)
  Units > (unit) > Class > "Show the classes <unit> can change to" now also lists, under "Qualify", the classes the unit
  could pass a class trial for (only classes the game allows that character: right sex, not barred). "Qualify" asks once
  more, then does what passing the trial does, by the game's own step: the class is qualified and any stat below the
  class's minimum is raised to it. The class then appears in the change list above it; changing is still a separate step.
  - Divine classes and Dancer each have one unique item (Demonic Swordguard, Dancer's Necklace, ...). As in the trial,
    qualifying uses it up (from the unit's items, else the convoy), and the game gives it back when the qualification is
    returned at the temple or the unit leaves the army. That single item is the game's "one unit per Divine class" rule,
    so Qualify keeps it: no item, no qualifying; a class another unit already holds is refused (return it at the temple
    first); guests are refused (the game never gives a guest's item back).
  - Other classes: the license (Beginner .. Master License) is not taken.
  - A class above the tiers the trial menu offers yet is marked "the game would not offer this trial yet"; it still works
    (the game lets a qualified unit change into it), but it is ahead of the story.
  - Not in a temporary class, not during a battle. Load an older save to undo.

Abilities and class (new in 2.1)
  Units > (unit) > Abilities, and the same on the web page under the unit:
  - Abilities and combat arts the unit has learned, equipped ones marked E. "Equip" / "Take off" use the functions
    the game's own skill menu uses, so its limits apply: 5 abilities, 3 combat arts (more with extra-slot effects).
  - Learned abilities are not stored by the game: it works them out from level, ranks, the current class and every
    mastered class. So the EXP, rank and class EXP buttons teach abilities like battles do, and like after a battle
    the editor equips the new ones while slots are free (the status line says how many). The rest wait under
    "Learned, not equipped".
  Units > (unit) > Class: "Show the classes <unit> can change to" lists only the classes the game's own class change
  menu would offer (passed class trials, right sex, not barred for that character). "Change" asks once more, then runs
  the game's own class change (the same as at the temple). Not possible in a temporary class.
  During a battle (enemies loaded) abilities and classes cannot be changed: do it at base or on the world map.

Web editor (new in 2.0, page redesigned in 2.5)
  While the game runs, the same editor is a page in your browser: http://127.0.0.1:8787 (F8 > FEFW Editor shows the
  address and has an "Open in browser" button). It works with the F8 window closed, so you can keep it on a second
  monitor or alt-tab to it. Only this PC can open it (it listens on 127.0.0.1, not on your network).
  - Units: the roster on the left (search, Army / Others / All, sort by game order, name, level or class); the unit on
    the right with its level and EXP, and tabs: Level (levels, EXP, class EXP, skill ranks), Stats, Items (and giving
    an item), Abilities, Class (change, Qualify), Mount, Supports. "Army actions" under the roster holds the
    everyone-at-once buttons; each asks first.
  - Inventory: search and category chips, add to the convoy, give to any unit, add a whole category (asks first), and
    the convoy with the same items grouped (Take out 1 / All, which asks first).
  - Free time and Gold: as in the F8 window, with a timeline of how far the clock can go back.
  - Every result shows as a message in the corner; a button shows a spinner until the game has answered.
  - Keys: 1-4 switch sections, / jumps to the search box, Up / Down move through the roster, Esc closes a question.
  - Dark, light or Auto (follows Windows): the button at the bottom left.
  The page is the file web\index.html in this folder, read again on each load: a new page only needs a browser refresh.
  If port 8787 is taken, the editor uses the next free one up to 8796 (the F8 window shows which).

The editor has four tabs along the top (new in 1.7): Units, Inventory, Free time and Gold. Only the open
one is shown; it is the one in [brackets]. To give an item to a unit, choose it in Inventory, then open the unit
in Units > Items.

Gold
  +1,000 / +10,000 / +100,000 / +1,000,000 / Max, -10,000 / -100,000, or pick an exact amount and "Set gold".
  The game's own limit is 0 to 9,999,999.

Units (every unit of your army; units on the other player lists are under "Other units")
  Pick the amounts with the sliders under "Amounts for the buttons below", then use a unit's buttons:
  - "+N levels", "+N EXP", "Max level": real level-ups. The game's own stat roll runs once per level gained, so
    growth mods (FEFW Plus3 Stats) apply to these levels too. 100 EXP = 1 level, max level 99.
  - Class EXP: "+N class EXP", "Max class EXP" (capped at the class's maximum, as in the game).
    A unit in a temporary class gets no class EXP, the same as after a battle.
  - Skill ranks: the 13 tracks (Sword, Lance, Axe, Bow, Brawl, Black magic, White magic, Special, Infantry,
    Riding, Armor, Flying, Command): +N, "Next rank", "Max", or for all tracks at once.
  "All listed units" does the same for everyone at once.

Free time (new in 1.5)
  Shows the in-game date and time, when free time ends, and how much time is left.
  "Rewind 1 hour" / "Rewind 6 hours" (one time of day) / "Rewind 1 day" turn the clock back through the game's own
  set-time function, so you get that time back. The deadline stays the same.
  The rewind limit is the earliest time the editor has seen in this free time (shown under the buttons), so the
  clock stays inside it; tick "Allow rewinding past that" to go further (e.g. a save loaded late in its free time).
  Things that happen once a day (meals, training of the day) can come round again after a rewind.

Inventory (new in 1.1)
  Choose an item under "Inventory" with the search box: click "Type", type part of the name on the keyboard
  (Backspace deletes, Enter or Esc stops), then click the item in the results. Several words all have to match
  ("iron sw"). The Category slider (Weapons, Magic, Equipment, Gifts, Items, Other) narrows the results (or lists a whole category). On a controller, use the
  "Letters" buttons instead of the keyboard. Then set Count.
  - Whole category (1.6): pick a category (not "All") and a Count, click "Add every <category> item, N of each...",
    then "Yes, add them" (or Cancel). Nothing is added before Yes, and changing the category or count cancels it.
    Weapons and other single items only fill the free convoy spaces; the rest are left out (the confirmation shows
    how many spaces it needs). Gifts, materials and other stacking items stop at 999 each.
  - Convoy: "Add N <item> to the convoy", and in the convoy list "Take out 1" / "Take out all" (gone for good).
    Weapons and most items take one convoy space each; gifts, materials, food, licenses and coins stack up to 999.
  - A unit's items: Units > (unit) > Items. "Give <item>" (6 item slots, 24 spell slots; new items come at full
    uses), "Repair" / "Repair all" (back to full uses), "To convoy", "Delete" (gone for good).
    [E] marks an equipped item.
  Everything goes through the game's own inventory and convoy code (the same functions its menus and rewards use).

How it works: every change goes through the game's own code for applying battle EXP, which clamps the
values and works out levels and ranks, then the game's own level-up stat roll. Changes are kept when the game
saves. Best used outside battle animations (base, world map, or the battle map between actions); reopen a
unit's screen to see the new numbers.

Turn it off: rename the folder to start with "_" (like "_FEFW Editor"), or switch it off in the game's Mods menu.
If the game is a different version, the editor writes a line to the log and stays off.
