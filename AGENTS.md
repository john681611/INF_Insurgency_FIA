# Agent notes

This folder holds several Arma Reforger addons. Some are separate Git repos nested inside it (each has its own `AGENTS.md`).

The `Insurgency*` addons (`Insurgency Advanced`, `Insurgency Advanced FIA`, `Insurgency FIA`, `Insurgency FIA Ext Veh`, `Insurgency FIA Guerrilla Militia`) are tracked together by the Git repo rooted at this folder, hosted at https://github.com/john681611/INF_Insurgency_FIA (branch `main`). The root `.gitignore` ignores everything else.

- When publishing one of those addons or finishing a set of changes, suggest committing and pushing the repo changes to GitHub.
- Check `git status` first so uncommitted or unpushed work isn't missed.

## Reforger development knowledge

Before writing or changing Arma Reforger code (Enfusion scripts, prefabs, configs), read the wiki skill at `C:\Users\john6\Documents\My Games\ArmaReforgerWorkbench\addons\ReforgerDevSkill` (start with `reforgerwiki\SKILL.md` and `README.md`). It holds Enfusion API overviews, scripting patterns and gotchas. Add new lessons learned to it.

## Pending work (deliberately uncommitted)

**Keep Empty Mags** (new addon, its own nested git repo at https://github.com/john681611/Keep-Empty-Mags, not tracked here): it is being built with the AI-native SDLC playbook. Built and working locally (keep empties, "Reload and drop magazine", notifications, 13 languages); next the user publishes, then multiplayer tests (plan task 7). Read `Keep Empty Mags\AGENTS.md` before continuing. No code until the user accepts `plan.md`.

**Camp footprint blocked by its own saved cache** is committed (d6a0f6c) and confirmed on the server: `UpdateLayouts` ignores entities within `OWN_CACHE_RADIUS` of the camp's own cache, and the retry error names the blocker. If a camp still fails, read the `blocked by ... root ...` text in the log.

**Locally hosted scenarios need Insurgency Reforged's header defaults**: the base mod creates `m_Insurgency` with a script `new`, which skips attribute defaults, so a scenario conf without that block got 0 caches and failed startup (`configured=0`). `modded class INS_MissionParams` (INF_BuildingGrid.c) now sets the base defaults in its constructor, and the Everon confs carry an empty block again. See `ReforgerDevSkill\reforgerwiki\reforger\patterns\mission-header.md`.

**Defence slot fallback** is already committed and pushed: when the live scan finds no `SCR_SiteSlotEntity` (dedicated server), defences use the baked `INF_DefenceSlotCache` config set on the game mode prefab (`INS_AmbientPatrolManager` `m_sINFDefenceSlotCache`); the Everon mission generates it with `Tools/generate_defence_slot_cache.py`. See the README and `ReforgerDevSkill\reforgerwiki\reforger\patterns\composition-slots.md`.