enum INF_ESenseRepair
{
	NONE,
	CACHE_RESPAWN,
	CACHE_REPLACE,
	CAMP_REBUILD,
	CAMP_OWNERSHIP,
	OFFICER_DROP,
	OFFICER_FLAG_ON,
	OFFICER_FLAG_OFF
}

class INF_SenseFault
{
	string m_sId;
	string m_sDetail;
	INF_ESenseRepair m_eRepair;
	int m_iIndex = -1;
	string m_sKey;
}

// Rare server-side audit of the objectives: it compares the cache, camp and officer rosters and the zone objective
// counts with what exists in the world, and repairs a mismatch the way a restart would. Harmless bookkeeping drift
// (a destroyed counter, a zone cache flag, stale task counts) is corrected at once. Anything that spawns, deletes or
// hands over must be seen on two passes in a row (RECHECK_MS apart) before it is repaired, so a state that is only
// briefly inconsistent (a cache exploding, a camp capture retrying) is never touched. Each fault is repaired at most
// REPAIR_LIMIT times per session, then only reported. It has no timer of its own: the zone loop calls Step every
// tick, which only compares the world time with the next due time, so it pauses while the loop sleeps.
class INF_SenseCheck
{
	static const int RECHECK_MS = 30000;
	static const int RESPAWN_DELAY_MS = 2000;
	static const int REPAIR_LIMIT = 3;
	static const float CACHE_DRIFT = 5;
	static const float CACHE_SINK = 2;

	protected INS_AmbientPatrolManager m_Patrols;
	protected int m_iIntervalMS;
	protected ref INF_LoopTimer m_Timer = new INF_LoopTimer();
	protected bool m_bStopped = true;
	protected ref array<ref INF_SenseFault> m_aFaults = {};
	protected ref map<string, string> m_mSuspects = new map<string, string>();
	protected ref map<string, int> m_mRepairs = new map<string, int>();
	protected ref map<string, string> m_mReported = new map<string, string>();

	void INF_SenseCheck(INS_AmbientPatrolManager patrols)
	{
		m_Patrols = patrols;
	}

	void Start(int minutes)
	{
		if (!Replication.IsServer())
			return;
		if (minutes <= 0)
		{
			Print("[INF_SenseCheck] Objective sense check is off (m_iINFSenseCheckMinutes = 0).");
			return;
		}
		m_iIntervalMS = minutes * 60000;
		m_bStopped = false;
		Schedule(m_iIntervalMS);
		Print(string.Format("[INF_SenseCheck] Objective sense check runs every %1 minute(s).", minutes));
	}

	void Stop()
	{
		m_bStopped = true;
		GetGame().GetCallqueue().Remove(DelayedRespawn);
	}

	protected void Schedule(int delay)
	{
		m_Timer.Reschedule(GetGame().GetWorld().GetWorldTime(), delay);
	}

	// Called from the zone loop's tick; a timestamp compare unless a pass is due.
	void Step()
	{
		if (m_bStopped || !m_Timer.Due(GetGame().GetWorld().GetWorldTime(), m_iIntervalMS))
			return;
		Pass();
	}

	static bool Present(IEntity entity)
	{
		return entity && !entity.IsDeleted();
	}

	protected void Pass()
	{
		if (m_bStopped)
			return;
		INS_IntelManager intel = INS_IntelManager.GetInstance();
		INF_ZoneStateSystem zones = m_Patrols.INF_GetZoneStates();
		// Due() already set the next pass a full interval away.
		if (!intel || !zones || !intel.INF_IsIntelReady() || !zones.IsPersistenceReady())
			return;
		m_aFaults.Clear();
		CheckCaches(intel, zones);
		CheckCamps(zones);
		CheckOfficers(zones);
		CheckObjectives(intel, zones);
		Resolve();
	}

	protected void Add(string id, string detail, INF_ESenseRepair repair, int index = -1, string key = "")
	{
		INF_SenseFault fault = new INF_SenseFault();
		fault.m_sId = id;
		fault.m_sDetail = detail;
		fault.m_eRepair = repair;
		fault.m_iIndex = index;
		fault.m_sKey = key;
		m_aFaults.Insert(fault);
	}

	protected void CheckCaches(INS_IntelManager intel, INF_ZoneStateSystem zones)
	{
		array<IEntity> entities = {};
		array<vector> positions = {};
		array<bool> destroyed = {};
		// A destruction still in flight or a recovery in progress: look again next pass.
		if (!intel.INF_GetCacheAudit(entities, positions, destroyed))
			return;
		int zoneSites = zones.GetCaches().Count();
		if (!intel.INF_IsCacheRosterComplete() || zoneSites != entities.Count())
		{
			Add("caches:roster", string.Format("cache registries disagree: selected=%1, registered=%2, zone sites=%3",
				INF_ForestCampRewards.CacheCount(), entities.Count(), zoneSites), INF_ESenseRepair.NONE);
			return;
		}
		intel.INF_RecountDestroyedCaches();
		foreach (int i, IEntity cache : entities)
		{
			vector pos = positions[i];
			if (zones.SyncCacheDestroyed(pos, destroyed[i]))
				Print(string.Format("[INF_SenseCheck] Zone registry disagreed with intel on cache %1 at %2 (destroyed=%3); corrected.",
					i, pos, destroyed[i]), LogLevel.WARNING);
			if (destroyed[i])
				continue;
			string id = "cache:" + i;
			if (!Present(cache))
			{
				Add(id + ":missing", string.Format("live cache %1 at %2 has no entity; it was removed without a destruction callback", i, pos),
					INF_ESenseRepair.CACHE_RESPAWN, i);
				continue;
			}
			vector origin = cache.GetOrigin();
			float drift = Math.Sqrt(vector.DistanceSqXZ(origin, pos));
			if (drift > CACHE_DRIFT || pos[1] - origin[1] > CACHE_SINK)
			{
				Add(id + ":moved", string.Format("live cache %1 is at %2, %3 m from its position %4", i, origin, drift, pos),
					INF_ESenseRepair.CACHE_REPLACE, i);
				continue;
			}
			DamageManagerComponent damage = DamageManagerComponent.Cast(cache.FindComponent(DamageManagerComponent));
			if (damage && damage.IsDestroyed())
				Add(id + ":wrecked", string.Format("live cache %1 at %2 is destroyed but was never credited", i, pos),
					INF_ESenseRepair.CACHE_REPLACE, i);
		}
	}

	protected void CheckCamps(INF_ZoneStateSystem zones)
	{
		INF_ForestCamps camps = m_Patrols.INF_GetForestCamps();
		if (!camps)
			return;
		array<ref INF_ForestCampSite> sites = camps.GetSites();
		if (sites.Count() != zones.CampCount())
			Add("camps:roster", string.Format("camp registries disagree: sites=%1, camp zones=%2", sites.Count(), zones.CampCount()),
				INF_ESenseRepair.NONE);
		foreach (INF_ForestCampSite site : sites)
		{
			string id = "camp:" + site.m_Key;
			bool propsMissing = site.m_Props.IsEmpty();
			bool arsenal;
			foreach (IEntity root : site.m_Props)
			{
				if (!Present(root))
					propsMissing = true;
				else if (!arsenal && INF_ForestCamps.FindArsenal(root))
					arsenal = true;
			}
			if (propsMissing)
			{
				Add(id + ":props", string.Format("camp %1 at %2 has lost its composition", site.m_Key, site.m_Position),
					INF_ESenseRepair.CAMP_REBUILD, -1, site.m_Key);
				continue;
			}
			if (!arsenal)
			{
				Add(id + ":arsenal", string.Format("camp %1 at %2 has lost its arsenal", site.m_Key, site.m_Position),
					INF_ESenseRepair.CAMP_REBUILD, -1, site.m_Key);
				continue;
			}
			INS_AmbientPatrolZoneState state = zones.GetCell(site.m_Position);
			if (!state || state.m_INFCamp != site)
				Add(id + ":zone", string.Format("camp %1 at %2 has no camp zone", site.m_Key, site.m_Position), INF_ESenseRepair.NONE);
			else if (state.m_bINFPermanent && !site.m_Friendly)
				Add(id + ":ownership", string.Format("camp %1 is secured but was never handed to the players", site.m_Key),
					INF_ESenseRepair.CAMP_OWNERSHIP, -1, site.m_Key);
			else if (site.m_Friendly && !state.m_bINFPermanent)
				Add(id + ":unsecured", string.Format("camp %1 belongs to the players but its zone is not secured", site.m_Key),
					INF_ESenseRepair.NONE);
		}
	}

	protected void CheckOfficers(INF_ZoneStateSystem zones)
	{
		if (!zones.OfficersEnabled())
			return;
		array<string> keys = {};
		zones.CollectOfficerKeys(keys);
		foreach (string key : keys)
		{
			string id = "officer:" + key;
			INS_AmbientPatrolZoneState state = zones.GetZone(key);
			if (!state)
			{
				Add(id + ":orphan", "saved officer zone " + key + " no longer exists, so the officer objective could never clear",
					INF_ESenseRepair.OFFICER_DROP, -1, key);
				continue;
			}
			if (state.m_bINFPermanent)
			{
				Add(id + ":secured", "officer zone " + key + " is secured but its officer is still counted",
					INF_ESenseRepair.OFFICER_DROP, -1, key);
				continue;
			}
			IEntity officer = INF_Officers.Tracked(key);
			if (Present(officer))
			{
				DamageManagerComponent damage = DamageManagerComponent.Cast(officer.FindComponent(DamageManagerComponent));
				INF_PrisonerComponent prisoner = INF_PrisonerComponent.Cast(officer.FindComponent(INF_PrisonerComponent));
				if ((damage && damage.IsDestroyed()) || (prisoner && prisoner.IsCaptured()))
				{
					Add(id + ":down", "the officer of zone " + key + " is dead or captured but still counted",
						INF_ESenseRepair.OFFICER_DROP, -1, key);
					continue;
				}
			}
			if (!state.m_bINFOfficer || !state.m_INFOfficerPost)
				Add(id + ":flag", "zone " + key + " holds a saved officer but has no officer post", INF_ESenseRepair.OFFICER_FLAG_ON, -1, key);
		}
		foreach (INS_AmbientPatrolZoneState zone : zones.GetZones())
		{
			if (!zone.m_bINFOfficer && !zone.m_INFOfficerPost)
				continue;
			string zoneKey = INF_BuildingGrid.Key(zone.m_vCenter);
			if (!keys.Contains(zoneKey))
				Add("officer:" + zoneKey + ":stale", "zone " + zoneKey + " has an officer post but no saved officer",
					INF_ESenseRepair.OFFICER_FLAG_OFF, -1, zoneKey);
		}
	}

	// The task titles and the victory check use cached counts; refresh them when the zones say otherwise.
	protected void CheckObjectives(INS_IntelManager intel, INF_ZoneStateSystem zones)
	{
		int campsTotal, campsCaptured, zonesTotal, zonesCaptured;
		bool officersCleared;
		if (!intel.INF_GetCaptureCounts(campsTotal, campsCaptured, zonesTotal, zonesCaptured, officersCleared))
			return;
		map<string, bool> zoneCells = new map<string, bool>();
		map<string, bool> campCells = new map<string, bool>();
		m_Patrols.INF_CollectCaptureObjectives(zoneCells, campCells);
		int liveCampsCaptured = INF_CaptureObjectiveCells.Captured(campCells);
		int liveZonesCaptured = INF_CaptureObjectiveCells.Captured(zoneCells);
		bool liveOfficersCleared = zones.OfficersCleared();
		if (campsTotal == campCells.Count() && campsCaptured == liveCampsCaptured && zonesTotal == zoneCells.Count()
			&& zonesCaptured == liveZonesCaptured && officersCleared == liveOfficersCleared)
			return;
		Print(string.Format("[INF_SenseCheck] Objective counts were stale (camps %1/%2 shown, %3/%4 actual; zones %5/%6 shown, %7/%8 actual); refreshing.",
			campsCaptured, campsTotal, liveCampsCaptured, campCells.Count(), zonesCaptured, zonesTotal, liveZonesCaptured, zoneCells.Count()), LogLevel.WARNING);
		if (officersCleared != liveOfficersCleared)
			Print(string.Format("[INF_SenseCheck] Officers cleared was %1 but is %2.", officersCleared, liveOfficersCleared), LogLevel.WARNING);
		intel.INF_QueueCampaignObjectives();
	}

	protected void Resolve()
	{
		map<string, string> seen = new map<string, string>();
		bool recheck;
		int repaired;
		foreach (INF_SenseFault fault : m_aFaults)
		{
			seen.Set(fault.m_sId, fault.m_sDetail);
			if (fault.m_eRepair == INF_ESenseRepair.NONE)
			{
				Report(fault.m_sId, fault.m_sDetail + "; report only, needs an administrator");
				continue;
			}
			int repairs = m_mRepairs.Get(fault.m_sId);
			if (repairs >= REPAIR_LIMIT)
			{
				Report(fault.m_sId, string.Format("%1; repaired %2 times already, so something keeps undoing it. Giving up; check the log around the earlier repairs",
					fault.m_sDetail, repairs));
				continue;
			}
			if (!m_mSuspects.Contains(fault.m_sId))
			{
				Print(string.Format("[INF_SenseCheck] Suspect %1: %2; confirming in %3 s.", fault.m_sId, fault.m_sDetail, RECHECK_MS / 1000), LogLevel.WARNING);
				recheck = true;
				continue;
			}
			m_mRepairs.Set(fault.m_sId, repairs + 1);
			// A repaired fault that comes back must be confirmed again.
			seen.Remove(fault.m_sId);
			repaired++;
			Print(string.Format("[INF_SenseCheck] Confirmed %1: %2; repairing (%3 of %4).", fault.m_sId, fault.m_sDetail, repairs + 1, REPAIR_LIMIT), LogLevel.ERROR);
			if (!Repair(fault))
				Print("[INF_SenseCheck] Repair of " + fault.m_sId + " failed; it will be checked again next pass.", LogLevel.ERROR);
		}
		m_mSuspects = seen;
		array<string> cleared = {};
		foreach (string reportedId, string reportedDetail : m_mReported)
		{
			if (!seen.Contains(reportedId))
				cleared.Insert(reportedId);
		}
		foreach (string clearedId : cleared)
			m_mReported.Remove(clearedId);
		if (m_aFaults.IsEmpty())
			Print("[INF_SenseCheck] Objectives match the world.", LogLevel.VERBOSE);
		else
			Print(string.Format("[INF_SenseCheck] Pass found %1 issue(s); %2 repaired.", m_aFaults.Count(), repaired));
		if (recheck)
			Schedule(RECHECK_MS);
		else
			Schedule(m_iIntervalMS);
	}

	// Report-only faults are logged when they appear or change, not every pass.
	protected void Report(string id, string detail)
	{
		if (m_mReported.Get(id) == detail)
			return;
		m_mReported.Set(id, detail);
		Print("[INF_SenseCheck] " + id + ": " + detail + ".", LogLevel.ERROR);
	}

	protected bool Repair(INF_SenseFault fault)
	{
		INF_ZoneStateSystem zones = m_Patrols.INF_GetZoneStates();
		INF_ForestCamps camps = m_Patrols.INF_GetForestCamps();
		INF_ESenseRepair repair = fault.m_eRepair;
		if (repair == INF_ESenseRepair.CACHE_RESPAWN)
			return RespawnCache(fault.m_iIndex);
		if (repair == INF_ESenseRepair.CACHE_REPLACE)
			return ReplaceCache(fault.m_iIndex);
		if (!zones)
			return false;
		if (repair == INF_ESenseRepair.OFFICER_DROP)
		{
			INF_Officers.Down(fault.m_sKey);
			return !zones.IsOfficerKey(fault.m_sKey);
		}
		if (repair == INF_ESenseRepair.OFFICER_FLAG_ON || repair == INF_ESenseRepair.OFFICER_FLAG_OFF)
		{
			INS_AmbientPatrolZoneState officerZone = zones.GetZone(fault.m_sKey);
			if (!officerZone)
				return false;
			zones.RepairOfficerFlag(officerZone, repair == INF_ESenseRepair.OFFICER_FLAG_ON);
			return true;
		}
		INF_ForestCampSite site = FindCamp(camps, fault.m_sKey);
		if (!site)
			return false;
		if (repair == INF_ESenseRepair.CAMP_REBUILD)
			return camps.Rebuild(site);
		if (repair == INF_ESenseRepair.CAMP_OWNERSHIP)
		{
			INS_AmbientPatrolZoneState campZone = zones.GetCell(site.m_Position);
			if (!campZone || !camps.MakeFriendly(site))
				return false;
			campZone.m_bINFObjectiveCaptured = true;
			zones.CommitCaptureState(campZone);
			return true;
		}
		return false;
	}

	protected static INF_ForestCampSite FindCamp(INF_ForestCamps camps, string key)
	{
		if (!camps)
			return null;
		foreach (INF_ForestCampSite site : camps.GetSites())
		{
			if (site.m_Key == key)
				return site;
		}
		return null;
	}

	// A moved or wrecked cache is deleted and its slot cleared first; the new one spawns a moment later, so the
	// startup spawn path cannot adopt the old entity before its deletion completes.
	protected bool ReplaceCache(int index)
	{
		INS_IntelManager intel = INS_IntelManager.GetInstance();
		if (!intel)
			return false;
		IEntity old = intel.INF_GetCacheEntity(index);
		intel.INF_ReplaceCacheEntity(index, null);
		if (Present(old))
			SCR_EntityHelper.DeleteEntityAndChildren(old);
		GetGame().GetCallqueue().CallLater(DelayedRespawn, RESPAWN_DELAY_MS, false, index);
		return true;
	}

	protected void DelayedRespawn(int index)
	{
		RespawnCache(index);
	}

	protected bool RespawnCache(int index)
	{
		if (m_bStopped)
			return false;
		INS_IntelManager intel = INS_IntelManager.GetInstance();
		INS_CacheSpawnManager spawner = INS_CacheSpawnManager.GetInstance();
		array<IEntity> entities = {};
		array<vector> positions = {};
		array<bool> destroyed = {};
		if (!intel || !spawner || !intel.INF_GetCacheAudit(entities, positions, destroyed) || index < 0 || index >= entities.Count())
		{
			Print(string.Format("[INF_SenseCheck] Cannot respawn cache %1 now; it will be checked again next pass.", index), LogLevel.ERROR);
			return false;
		}
		if (destroyed[index] || Present(entities[index]))
			return true;
		vector pos = positions[index];
		IEntity cache = spawner.INF_RespawnCache(pos);
		if (Present(cache) && !Present(intel.INF_GetCacheEntity(index)))
			intel.INF_ReplaceCacheEntity(index, cache);
		bool restored = Present(cache) && intel.INF_GetCacheEntity(index) == cache;
		if (restored)
			Print(string.Format("[INF_SenseCheck] Cache %1 respawned at %2; its intel and map hints are kept.", index, pos), LogLevel.WARNING);
		else
			Print(string.Format("[INF_SenseCheck] Cache %1 could not be respawned at %2; it will be checked again next pass.", index, pos), LogLevel.ERROR);
		return restored;
	}
}
