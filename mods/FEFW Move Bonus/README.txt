FEFW Move Bonus 1.0 - Fire Emblem: Fortune's Weave (update 131072) on Obelisk Chamber 0.3.1 or newer

In a battle, put the map cursor on one of your units and press F7: that unit gets +5 Move until the phase ends (your next
phase is a fresh start). One unit at a time: pressing on another unit moves the bonus to it. Enemies never get it.

Settings: fefw_move.ini next to this file (read when the game starts):
  key = F7      F1..F24, A..Z, 0..9, NUMPAD0..NUMPAD9, INSERT, HOME, END, PAGEUP, PAGEDOWN, or a key code such as 0x76
  bonus = 5     1..20
Pick a key the game and Obelisk Chamber don't use (F8 opens the Mods window).

After pressing, move the cursor off the unit and back (or select it) so the game draws the new movement range.
F8 > Mods > "FEFW Move Bonus" shows the key and who has the bonus.

How it works: the game keeps temporary bonuses for each stat (from skills and items) and rebuilds them on its own; the mod
adds 5 to Move's there and adds it again whenever the game rebuilds it, then takes it off when the phase ends. Nothing is
written to the save or the unit's own stats.

Install: mods\FEFW Move Bonus\exefs\fefw_move.dll and mods\FEFW Move Bonus\fefw_move.ini. No Set up needed; restart the game.
