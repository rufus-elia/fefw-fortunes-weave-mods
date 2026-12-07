FEFW Renown x10 - Fire Emblem: Fortune's Weave (update 131072), Obelisk Chamber exefs patch
=========================================================================================

Every renown gain is multiplied by 10: battles (renown for defeating enemies), quests, events, the world map.
Renown losses are left as they are, and the game's own renown cap still applies.

Install: this folder in "mods", then run Set up again (it changes the game's code, like EXP x15).
Turn it off: rename the folder to start with "_" (like "_FEFW Renown x10") and run Set up again.

How: all renown gains go through one game function (0x8b8a10). The patch multiplies the amount there, before the
game adds it or shows the renown popup, so the popup shows the multiplied gain.
Works together with FEFW EXP x15 and FEFW Plus3 Stats (its code sits in a different spot of the code cave).
