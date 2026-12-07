FEFW Stat Cap 1.0 - Speed and Dex limit 200 for Fire Emblem: Fortune's Weave (update 131072) on Obelisk Chamber 0.3.1 or newer

What it does
  Raises the stat limit of Speed and Dex (the game's "Technique") from 99 to 200 for your units. Everything else stays at 99.
  The game caps a stat at min(class limit, character limit) + class modifier. This mod raises both limits in the game data
  loaded in memory: every class, and every character in your army (checked every 2 seconds, so new recruits get it too).
  Enemies keep their 99. The class modifier still applies (a class with -2 Speed caps at 198).
  Stats don't jump by themselves: units grow past 99 through level ups (and stat boosters).

Install
  mods\FEFW Stat Cap\exefs\fefw_statcap.dll. No Set up needed (it's a code mod DLL, like the editor); restart the game.
  F8 > Mods shows "FEFW Stat Cap" with the counts. The log says "FEFW Stat Cap 1.0 ready".

Turn off
  Rename the folder to "_FEFW Stat Cap" and restart. Nothing is written to the save; stats over 99 stay in the save but the game
  then holds them at the normal cap.
