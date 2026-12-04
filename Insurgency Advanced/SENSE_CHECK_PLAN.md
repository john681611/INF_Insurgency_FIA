# Objective sense check

Status: implemented (`Scripts/Game/INF_SenseCheck.c`). Static tests in `Tests/validate_sense_check.py`.
Not yet compiled or played in Workbench; see "Manual test" below.

## Problem

In a playthrough a live cache disappeared from the world. Its objective stayed open, so players searched
for something that no longer existed. A restart fixed it, because startup respawns every non-destroyed
cache from the saved roster. Nothing checked this while the mission ran: after startup the cache, camp
and officer systems trust their registries for the rest of the session.

The cause is unknown (a garbage-collector mod, a destruction path that skips `OnCacheDestroyed`, or
physics). The check works whatever the cause, and its log names what it found so the next incident can
be traced.

## Shape

- Server only, grid missions only. Owned by `INS_AmbientPatrolManager` and created in
  `INF_StaticCampLayoutsReady()`, once camps, caches, intel and officers are ready.
- No timer of its own. The zone loop (`ZoneTick`) calls `INF_StepUpkeep()` each tick, which calls
  `INF_SenseCheck.Step()`. That is one `INF_LoopTimer.Due()` compare unless a pass is due. The check never
  keeps the loop awake, so it pauses while the server is empty.
- Interval: `m_iINFSenseCheckMinutes` on the patrol manager (default 5, 0 turns it off), also a mission
  header setting.
- **Two strikes.** A fault that spawns, deletes or hands anything over must be seen on two passes 30 s apart
  (`RECHECK_MS`) before it is repaired. This rides out the cache explosion sequence, camp capture retries
  and squads still spawning. If the loop sleeps in between, the confirmation happens when it wakes.
- **Repair budget.** Each fault id is repaired at most 3 times per session, then only reported, so a fight
  with something that keeps removing it shows up in the log instead of looping.
- **Logging.** A clean pass logs at VERBOSE only. Every fault, confirmation, repair and outcome is logged
  with `[INF_SenseCheck]`. Report-only faults log when they appear or change, not every pass.
- Players are not told about repairs.

## Checks

Immediate = harmless bookkeeping corrected at once. Repair = two strikes, then fixed. Report = logged only.

### Caches

| Id | Check | Action |
|---|---|---|
| `caches:roster` | roster, intel arrays and zone cache registry agree in size | report |
| (none) | destroyed counter equals the destroyed flags | immediate: recount, save intel, refresh task |
| (none) | zone registry destroyed flag equals the intel flag | immediate: copy the intel flag |
| `cache:N:missing` | live cache has no entity | repair: respawn in place |
| `cache:N:moved` | live cache more than 5 m (XZ) from its spot, or more than 2 m below it | repair: delete, respawn in place |
| `cache:N:wrecked` | live cache's damage manager is destroyed but it was never credited | repair: delete, respawn intact |

Respawn uses the startup path, `INS_CacheSpawnManager.SpawnCacheAt(pos)`. Upstream `SpawnCacheAt` calls
`RegisterCache`, and `INS_IntelManager.RegisterCache` now hands the new entity the vanished one's slot
(`INF_ReplaceCacheEntity`). The roster index is kept, so intel counts, revealed state, hints and saves stay
attached, and the upstream destruction hook (`IsRegisteredCache`) credits the new cache. A moved or wrecked
cache is deleted first and the respawn follows 2 s later, so the spawn path cannot adopt the old entity.

### Camps

| Id | Check | Action |
|---|---|---|
| `camps:roster` | camp sites equal camp zones | report |
| `camp:K:props` | the composition is missing | repair: `INF_ForestCamps.Rebuild` |
| `camp:K:arsenal` | the composition has no arsenal | repair: `Rebuild` |
| `camp:K:zone` | the camp has no camp zone | report |
| `camp:K:ownership` | the zone is secured but the camp was never handed over | repair: `MakeFriendly`, commit the capture |
| `camp:K:unsecured` | the camp is friendly but its zone is not secured | report |

`Rebuild` repeats the startup placement without the footprint test (its own wreckage or players would
block it), rebinds the arsenal search (search state is saved per reward id), and hands a secured camp back.
Missing service stands are not a sense-check fault: `INF_ForestCamps.StepServices` retries them.

### Officers

| Id | Check | Action |
|---|---|---|
| `officer:K:orphan` | a saved officer's zone no longer exists | repair: drop him (counts as cleared) |
| `officer:K:secured` | a saved officer's zone is secured | repair: drop him |
| `officer:K:down` | the tracked officer is dead or captured but still saved | repair: drop him |
| `officer:K:flag` | the zone holds a saved officer but has no officer post | repair: restore the post |
| `officer:K:stale` | a zone has an officer post but no saved officer | repair: clear it |

Live officers are tracked by zone key (`INF_Officers.Track`, set in `INF_MarkOfficer`, cleared by `Down`).

### Objectives

If the camp, zone or officer counts shown in the tasks differ from `INF_CollectCaptureObjectives` and
`OfficersCleared()`, the objective update is queued again (immediate). This also re-runs the victory check.

## Shared zone-loop timing

The check added `INF_LoopTimer` (`INF_BlockControl.c`): `Due(now, interval)` and `Reschedule(now, delay)`.
Every timed step on the zone loop now uses it instead of its own timestamp field or call-queue timer:
patrol proximity, counterattack step and monitor, camp service stands, captured prisoners and the sense
check. Prisoners and stands moved off their own repeating timers onto the loop as part of this work.

## Manual test (Workbench, Game Master)

1. Delete a live cache. Within one interval plus 30 s it is back at the same spot with its hints. Destroy it:
   credited, counter and task correct.
2. Push a cache 20 m away. It is replaced at its spot.
3. Delete a hostile camp's composition. It is rebuilt; a used arsenal search stays used.
4. Delete a secured camp's composition. It is rebuilt as friendly with spawning and its stand.
5. Delete the same cache 4 times. After the third repair the check only reports it.
6. Capture a prisoner: he stays restrained and starts loitering; left far behind, he is cleaned up.
7. Secure a camp: its stand appears.
8. Clean run: no `[INF_SenseCheck]` lines above verbose.
