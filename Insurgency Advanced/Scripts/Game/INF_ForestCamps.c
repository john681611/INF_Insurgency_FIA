modded class SCR_Faction
{
	int INF_GetBaseCallsignCount()
	{
		return m_aBaseCallsigns.Count();
	}
}

// Base callsigns shared by secured camps and player-built bases, so no two get the same name until the faction's list runs out.
class INF_BaseNames
{
	// Used callsign indexes per faction key; each faction has its own pool size.
	protected static ref map<string, ref array<int>> s_mUsed;

	// A random unused callsign of the faction, or empty when the faction has none.
	static string NextCallsign(Faction faction)
	{
		SCR_Faction scrFaction = SCR_Faction.Cast(faction);
		if (!scrFaction)
			return string.Empty;
		int count = scrFaction.INF_GetBaseCallsignCount();
		if (count <= 0)
			return string.Empty;
		if (!s_mUsed)
			s_mUsed = new map<string, ref array<int>>();
		string key = scrFaction.GetFactionKey();
		array<int> used = s_mUsed.Get(key);
		if (!used)
		{
			used = {};
			s_mUsed.Set(key, used);
		}
		array<int> free = {};
		for (int i = 0; i < count; i++)
		{
			if (!used.Contains(i))
				free.Insert(i);
		}
		if (free.IsEmpty())
		{
			used.Clear();
			for (int i = 0; i < count; i++)
				free.Insert(i);
		}
		int index = free.GetRandomElement();
		SCR_MilitaryBaseCallsign callsign = scrFaction.GetBaseCallsignByIndex(index);
		if (!callsign)
			return string.Empty;
		used.Insert(index);
		return WidgetManager.Translate(callsign.GetCallsignShort());
	}
}

class INF_ForestCampSite
{
	string m_Key;
	vector m_Center;
	vector m_Position;
	float m_Yaw;
	string m_RewardID;
	ResourceName m_Composition;
	float m_FootprintRadius;
	bool m_LayoutReady;
	bool m_CompositionReady;
	bool m_Friendly;
	ref array<IEntity> m_Props = {};
	IEntity m_Service;
	string m_sLastFailure;
	// Restored from the save: placed even when something now blocks the footprint, so a restart cannot stall.
	bool m_bSaved;
}

[ComponentEditorProps(category: "Insurgency Advanced", description: "Replicated ownership of a permanently secured camp.")]
class INF_CampOwnershipComponentClass : ScriptComponentClass
{
}

class INF_CampOwnershipComponent : ScriptComponent
{
	[RplProp(onRplName: "QueueFactionUpdate")]
	protected string m_sFaction;

	protected bool m_bFactionWarning;

	bool CanBindFaction()
	{
		RplComponent replication = RplComponent.Cast(GetOwner().FindComponent(RplComponent));
		return Replication.IsServer() && replication && !replication.IsProxy();
	}

	bool BindFaction(Faction faction)
	{
		if (!CanBindFaction() || !faction)
		{
			Print("[INF_ForestCamps] Cannot bind camp ownership without server authority and a valid faction.", LogLevel.ERROR);
			return false;
		}
		INF_ForestCamps.SetCampFaction(GetOwner(), faction);
		m_sFaction = faction.GetFactionKey();
		QueueFactionUpdate();
		Replication.BumpMe();
		return true;
	}

	protected void QueueFactionUpdate()
	{
		if (m_sFaction.IsEmpty())
			return;
		GetGame().GetCallqueue().Remove(ApplyFaction);
		GetGame().GetCallqueue().CallLater(ApplyFaction, 0, false);
	}

	protected void ApplyFaction()
	{
		GetGame().GetCallqueue().Remove(ApplyFaction);
		Faction faction = GetGame().GetFactionManager().GetFactionByKey(m_sFaction);
		if (!faction)
		{
			if (!m_bFactionWarning)
				Print("[INF_ForestCamps] Replicated camp faction is not registered; waiting for faction initialization.", LogLevel.WARNING);
			m_bFactionWarning = true;
		}
		else
		{
			INF_ForestCamps.SetCampFaction(GetOwner(), faction);
			m_bFactionWarning = false;
		}
		// Relevance can add or remove children after the root has replicated.
		if (!Replication.IsServer() || !faction)
			GetGame().GetCallqueue().CallLater(ApplyFaction, 5000, false);
	}

	override void OnPostInit(IEntity owner)
	{
		SetEventMask(owner, EntityEvent.INIT);
	}

	override void EOnInit(IEntity owner)
	{
		QueueFactionUpdate();
	}

	override void OnDelete(IEntity owner)
	{
		GetGame().GetCallqueue().Remove(ApplyFaction);
		super.OnDelete(owner);
	}
}

class INF_ForestCell
{
	vector m_Center;
	int m_Trees;
}

class INF_ForestCamps
{
	static const int MAX_CAMPS = 20;
	static const ResourceName SERVICE_PREFAB = "{5753634EAFFBA2F6}Prefabs/Props/Military/Compositions/US/VehicleService_US.et";
	// The stand's own faction affiliation decides who may build, so use the variant matching the player faction.
	static const ResourceName BUILD_SERVICE_US = "{7649AC4689618998}Prefabs/Props/Military/Compositions/US/BuildingService_US.et";
	static const ResourceName BUILD_SERVICE_USSR = "{473DB1C66CAD5088}Prefabs/Props/Military/Compositions/USSR/BuildingService_USSR.et";
	static const ResourceName BUILD_SERVICE_FIA = "{57B4984773FCAFB1}Prefabs/Props/Military/Compositions/FIA/BuildingService_FIA.et";
	static ref array<float> SERVICE_OFFSETS = {2.0};
	// The building table is wider, so it steps outwards from the arsenal until it clears the composition's props.
	static ref array<float> BUILD_SERVICE_OFFSETS = {2.5, 3.0, 4.0, 5.0, 6.0};
	static const float STAND_CLEAR_RADIUS = 1.2;
	static const float STAND_CLEAR_HEIGHT = 1.5;
	static const int SERVICE_CHECK_MS = 30000;
	protected ref INF_LoopTimer m_ServiceTimer = new INF_LoopTimer();
	protected bool m_bServicesPending;
	protected static string s_sLastBlocker;
	// A saved reward cache is restored before the cache registry knows it, so the camp's own cache would otherwise block its footprint.
	static const float OWN_CACHE_RADIUS = 3;
	protected static bool s_bIgnoreOwnCache;
	protected static vector s_vOwnCache;
	// Server-side camp composition roots, and whether one is being spawned right now (its children initialise inside the spawn).
	protected static ref array<IEntity> s_aCampRoots;
	protected static bool s_bSpawningCamp;

	protected static array<IEntity> CampRoots()
	{
		if (!s_aCampRoots)
			s_aCampRoots = {};
		return s_aCampRoots;
	}

	// True for anything inside a camp composition placed by the camp system; false for player-built or GM compositions.
	static bool IsCampEntity(IEntity entity)
	{
		if (!entity)
			return false;
		if (s_bSpawningCamp)
			return true;
		return s_aCampRoots && s_aCampRoots.Contains(entity.GetRootParent());
	}
	static const float MIN_SPACING = 450;
	static const int SEARCH_BUDGET_MS = 10;
	static const int POOL_BUDGET_MS = 3;
	// Cells with fewer trees are open ground; the tree counts come free from the terrain scan.
	static const int MIN_TREES = 2;
	protected INS_AmbientPatrolManager m_Manager;
	protected ref map<string, ref INF_ForestCell> m_Cells = new map<string, ref INF_ForestCell>();
	protected ref array<string> m_Keys = {};
	protected ref array<vector> m_aKeyCenters = {};
	protected ref array<ref INF_ForestCampSite> m_Sites = {};
	protected ref array<vector> m_Buildings = {};
	protected ref array<float> m_aBuildingClearSq = {};
	protected int m_PublishedBuildings;
	protected ref array<vector> m_Settlements = {};
	protected int m_Index;
	protected int m_Attempt;
	protected float m_NavWaitSince = -1;
	protected bool m_Stopped;
	protected float m_SearchStarted;
	protected int m_iSpatialRejects;
	protected int m_iTerrainRejects;
	protected int m_iClearanceRejects;
	protected int m_iNavigationRejects;
	protected int m_iNavigationTimeouts;
	protected int m_iTestedLayouts;
	protected bool m_DiscoveryFinished;
	protected ref INF_TerrainIndex m_TerrainIndex;
	protected ref array<ref INF_ForestCampSite> m_Pool = {};
	// The list new sites are spaced against and added to: the mission's camps, or the background pool.
	protected array<ref INF_ForestCampSite> m_Target;
	protected bool m_FromCache;
	protected bool m_BuildingPool;
	protected string m_StartupFailure;

	void INF_ForestCamps(INS_AmbientPatrolManager manager)
	{
		m_Manager = manager;
		m_Target = m_Sites;
		m_TerrainIndex = new INF_TerrainIndex(manager);
	}

	bool LoadMapIndex()
	{
		array<ref INF_ForestCell> cells;
		if (!m_TerrainIndex.LoadMap(m_Buildings, m_Settlements, cells))
			return false;
		foreach (INF_ForestCell cell : cells)
			m_Cells.Set(INF_BuildingGrid.Key(cell.m_Center), cell);
		return true;
	}

	void SaveMapIndex()
	{
		array<ref INF_ForestCell> cells = {};
		foreach (string key, INF_ForestCell cell : m_Cells)
			cells.Insert(cell);
		m_TerrainIndex.SaveMap(m_Buildings, m_Settlements, cells);
	}

	void AddBuildingZones(INF_ZoneStateSystem zones)
	{
		for (int i = m_PublishedBuildings; i < m_Buildings.Count(); i++)
			zones.AddBuilding(m_Buildings[i]);
		m_PublishedBuildings = m_Buildings.Count();
	}

	void Index(IEntity entity)
	{
		vector pos = entity.GetOrigin();
		int kind = INF_BuildingGrid.Classify(entity);
		if (kind != INF_BuildingGrid.KIND_NONE)
			m_Buildings.Insert(INF_BuildingGrid.Encode(pos, kind));
		MapDescriptorComponent descriptor = MapDescriptorComponent.Cast(entity.FindComponent(MapDescriptorComponent));
		if (descriptor && (descriptor.GetBaseType() == 59 || descriptor.GetBaseType() == 60 || descriptor.GetBaseType() == 61))
			m_Settlements.Insert(pos);
		if (!BaseTree.Cast(entity))
			return;
		string key = INF_BuildingGrid.Key(pos);
		INF_ForestCell cell = m_Cells.Get(key);
		if (!cell)
		{
			cell = new INF_ForestCell();
			cell.m_Center = INF_BuildingGrid.Center(pos);
			m_Cells.Set(key, cell);
		}
		cell.m_Trees++;
	}

	void Begin()
	{
		Resource composition = Resource.Load(m_Manager.INF_GetCampComposition());
		float radius = m_Manager.INF_GetCampFootprintRadius();
		if (!composition || !composition.IsValid() || radius < 3 || radius > 24)
		{
			m_StartupFailure = "Mission initialisation is blocked: invalid camp setup. An administrator needs to check the server log.";
			Print("[INF_ForestCamps] Invalid camp composition or footprint radius (expected 3-24m); holding static-site startup.", LogLevel.ERROR);
			return;
		}
		INF_SaveWorldGuard.Ensure();
		INF_ForestCampRewards.BeginDiscovery();
		array<ref INF_ForestCampRewardSite> recovered = {};
		if (INF_ForestCampRewards.GetRecoveredSites(recovered))
		{
			foreach (INF_ForestCampRewardSite saved : recovered)
			{
				INF_ForestCampSite restored = new INF_ForestCampSite();
				restored.m_Key = saved.m_Key;
				restored.m_Center = saved.m_Center;
				restored.m_Position = saved.m_Position;
				restored.m_Yaw = saved.m_Yaw;
				restored.m_bSaved = true;
				ConfigureSite(restored);
				m_Sites.Insert(restored);
			}
			if (m_Sites.Count() != m_Manager.INF_GetCampCount())
				Print("[INF_ForestCamps] Preserving the saved camp roster; the camp-count setting only applies to a fresh selection.", LogLevel.WARNING);
			m_Manager.INF_FinishCampDiscovery(m_Sites);
			StartLayouts();
			return;
		}
		array<ref INF_ForestCampSite> cachedSites = {};
		if (m_TerrainIndex.LoadCandidates(cachedSites))
		{
			m_FromCache = true;
			SetCellOrderFromCache(cachedSites);
		}
		else
			BuildRandomCellOrder();
		m_SearchStarted = GetGame().GetWorld().GetWorldTime();
		GetGame().GetCallqueue().CallLater(SearchTick, 0, true);
	}

	protected void ShuffleCells()
	{
		for (int i = m_Keys.Count() - 1; i > 0; i--)
		{
			int other = Math.RandomInt(0, i + 1);
			string key = m_Keys[i];
			m_Keys[i] = m_Keys[other];
			m_Keys[other] = key;
			vector swap = m_aKeyCenters[i];
			m_aKeyCenters[i] = m_aKeyCenters[other];
			m_aKeyCenters[other] = swap;
		}
	}

	// A cached cell is only a hint; it goes through exactly the same checks as any other cell.
	protected void SetCellOrderFromCache(array<ref INF_ForestCampSite> cachedSites)
	{
		m_Keys.Clear();
		m_aKeyCenters.Clear();
		foreach (INF_ForestCampSite cached : cachedSites)
		{
			m_Keys.Insert(cached.m_Key);
			m_aKeyCenters.Insert(cached.m_Center);
		}
		ShuffleCells();
	}

	// Every grid cell is a candidate; HasRoom and the footprint checks reject unsuitable ones lazily.
	protected void BuildRandomCellOrder()
	{
		m_Keys.Clear();
		m_aKeyCenters.Clear();
		vector boundsMin, boundsMax;
		GetGame().GetWorld().GetBoundBox(boundsMin, boundsMax);
		int firstX = INF_BuildingGrid.CellIndex(boundsMin[0]);
		int lastX = INF_BuildingGrid.CellIndex(boundsMax[0]);
		int firstZ = INF_BuildingGrid.CellIndex(boundsMin[2]);
		int lastZ = INF_BuildingGrid.CellIndex(boundsMax[2]);
		for (int x = firstX; x <= lastX; x++)
		{
			for (int z = firstZ; z <= lastZ; z++)
			{
				vector center = Vector(x * INF_BuildingGrid.SIZE + INF_BuildingGrid.HALF, 0, z * INF_BuildingGrid.SIZE + INF_BuildingGrid.HALF);
				m_Keys.Insert(INF_BuildingGrid.Key(center));
				m_aKeyCenters.Insert(center);
			}
		}
		ShuffleCells();
	}

	string GetStartupFailure()
	{
		return m_StartupFailure;
	}

	static vector Offset(INF_ForestCampSite site, vector local)
	{
		float angle = site.m_Yaw * Math.DEG2RAD;
		return site.m_Position + Vector(local[0] * Math.Cos(angle) + local[2] * Math.Sin(angle), 0,
			-local[0] * Math.Sin(angle) + local[2] * Math.Cos(angle));
	}

	static vector InfantryPosition(INF_ForestCampSite site)
	{
		vector pos = Offset(site, "0 0 3");
		pos[1] = GetGame().GetWorld().GetSurfaceY(pos[0], pos[2]);
		return pos;
	}

	static void ExcludeSite(TraceParam trace, INF_ForestCampSite site, array<IEntity> exclusions)
	{
		trace.ExcludeArray = exclusions;
		foreach (IEntity prop : site.m_Props)
		{
			if (prop)
				ExcludeHierarchy(prop, exclusions);
		}
		IEntity cache = INF_ForestCampRewards.GetCacheEntity(site.m_RewardID);
		if (cache)
			ExcludeHierarchy(cache, exclusions);
	}

	static void ExcludeHierarchy(IEntity entity, array<IEntity> exclusions)
	{
		exclusions.Insert(entity);
		IEntity child = entity.GetChildren();
		while (child)
		{
			ExcludeHierarchy(child, exclusions);
			child = child.GetSibling();
		}
	}

	static bool DryFlat(vector pos, float baseHeight)
	{
		BaseWorld world = GetGame().GetWorld();
		float ground = world.GetSurfaceY(pos[0], pos[2]);
		EWaterSurfaceType waterType;
		float lakeArea;
		float water = SCR_WorldTools.GetWaterSurfaceY(world, pos, waterType, lakeArea);
		if (ground <= Math.Max(world.GetOceanBaseHeight(), water) + 0.5 || Math.AbsFloat(ground - baseHeight) > 0.65)
			return false;
		vector normal = SCR_TerrainHelper.GetTerrainNormal(pos, world);
		return vector.Dot(normal, vector.Up) >= 0.9781476;
	}

	// 0=valid, 1=terrain/water/slope, 2=obstructed layout.
	static int FootprintFailure(INF_ForestCampSite site, bool reserveRewardSlot = false, bool ignoreOwnCache = false)
	{
		s_bIgnoreOwnCache = ignoreOwnCache;
		if (ignoreOwnCache)
			s_vOwnCache = INF_ForestCampRewards.GetCachePosition(site.m_Position, site.m_Yaw);
		int failure = CheckFootprint(site, reserveRewardSlot);
		s_bIgnoreOwnCache = false;
		return failure;
	}

	protected static int CheckFootprint(INF_ForestCampSite site, bool reserveRewardSlot)
	{
		BaseWorld world = GetGame().GetWorld();
		s_sLastBlocker = string.Empty;
		float ground = world.GetSurfaceY(site.m_Position[0], site.m_Position[2]);
		int steps = Math.Ceil(site.m_FootprintRadius / 3.0);
		float spacing = site.m_FootprintRadius / steps;
		array<vector> footprints = {};
		for (int x = -steps; x <= steps; x++)
		{
			for (int z = -steps; z <= steps; z++)
			{
				vector sample = Offset(site, Vector(x * spacing, 0, z * spacing));
				if (!DryFlat(sample, ground))
					return 1;
				footprints.Insert(sample);
			}
		}
		foreach (vector point : footprints)
		{
			point[1] = world.GetSurfaceY(point[0], point[2]);
			if (!ClearVolume(point, 2.5, 3, site, true))
				return 2;
		}
		if (reserveRewardSlot && !RewardSlotClear(site))
			return 2;
		return 0;
	}

	static bool CampObstacleFilter(notnull IEntity entity, vector start, vector direction)
	{
		if (s_bIgnoreOwnCache)
		{
			IEntity root = entity;
			while (root.GetParent())
				root = root.GetParent();
			if (vector.DistanceXZ(root.GetOrigin(), s_vOwnCache) < OWN_CACHE_RADIUS)
				return false;
		}
		return !BaseTree.Cast(entity);
	}

	static bool ClearVolume(vector pos, float radius, float height, INF_ForestCampSite site = null, bool ignoreVegetation = false)
	{
		BaseWorld world = GetGame().GetWorld();
		array<vector> directions = {"1 0 0", "-1 0 0", "0 0 1", "0 0 -1"};
		foreach (vector direction : directions)
		{
			vector start = pos + direction * radius;
			vector end = pos - direction * radius;
			if (!DryFlat(start, pos[1]) || !DryFlat(end, pos[1]))
				return false;
			// Follow the terrain at each end instead of tracing into uphill ground.
			start[1] = world.GetSurfaceY(start[0], start[2]) + height + 0.05;
			end[1] = world.GetSurfaceY(end[0], end[2]) + 0.05;
			TraceParam trace = new TraceParam();
			trace.Start = start;
			trace.End = end;
			trace.Flags = TraceFlags.ENTS | TraceFlags.WORLD | TraceFlags.OCEAN;
			// TraceParam only holds a weak reference; keep the array alive through TraceMove.
			array<IEntity> exclusions = {};
			if (site)
				ExcludeSite(trace, site, exclusions);
			float fraction;
			if (ignoreVegetation)
				fraction = world.TraceMove(trace, CampObstacleFilter);
			else
				fraction = world.TraceMove(trace, null);
			if (fraction < 1)
			{
				s_sLastBlocker = DescribeBlocker(trace.TraceEnt, start + (end - start) * fraction, pos);
				return false;
			}
		}
		return true;
	}

	static string DescribeBlocker(IEntity entity, vector hit, vector sitePosition)
	{
		if (!entity)
			return string.Format("terrain/world at %1", hit);
		string prefab = "no prefab";
		EntityPrefabData data = entity.GetPrefabData();
		if (data)
			prefab = data.GetPrefabName();
		string childInfo = "no children";
		IEntity child = entity.GetChildren();
		if (child)
		{
			int children;
			string firstPrefab = "no prefab";
			EntityPrefabData childData = child.GetPrefabData();
			if (childData)
				firstPrefab = childData.GetPrefabName();
			while (child)
			{
				children++;
				child = child.GetSibling();
			}
			childInfo = string.Format("%1 children, first %2", children, firstPrefab);
		}
		string parentInfo = "top-level";
		IEntity root = entity.GetParent();
		if (root)
		{
			while (root.GetParent())
				root = root.GetParent();
			string rootPrefab = "no prefab";
			EntityPrefabData rootData = root.GetPrefabData();
			if (rootData)
				rootPrefab = rootData.GetPrefabName();
			parentInfo = string.Format("root %1 (%2) at %3, %4m from camp", root.ClassName(), rootPrefab, root.GetOrigin(), vector.DistanceXZ(root.GetOrigin(), sitePosition));
		}
		return string.Format("%1 (%2) at %3, %4m from camp, %5, %6", entity.ClassName(), prefab, entity.GetOrigin(), vector.DistanceXZ(entity.GetOrigin(), sitePosition), parentInfo, childInfo);
	}

	static bool RewardSlotClear(INF_ForestCampSite site)
	{
		vector pos = INF_ForestCampRewards.GetCachePosition(site.m_Position, site.m_Yaw);
		if (!DryFlat(pos, site.m_Position[1]))
			return false;
		return ClearVolume(pos, 2, 3, site, true);
	}

	static int NavigationTilesReady(INF_ForestCampSite site)
	{
		AIWorld ai = GetGame().GetAIWorld();
		if (!ai)
			return -1;
		NavmeshWorldComponent nav = ai.GetNavmeshWorldComponent("Soldiers");
		if (!nav)
			return -1;
		vector pos = InfantryPosition(site);
		if (!nav.IsTileLoaded(pos))
		{
			ai.RequestNavmeshLoad(pos);
			return 0;
		}
		if (!nav.IsTileValid(pos))
			return -1;
		return 1;
	}

	static int ValidateNavigation(INF_ForestCampSite site)
	{
		int tiles = NavigationTilesReady(site);
		if (tiles != 1)
			return tiles;
		AIWorld ai = GetGame().GetAIWorld();
		if (!ai)
			return -1;
		NavmeshWorldComponent nav = ai.GetNavmeshWorldComponent("Soldiers");
		if (!nav)
			return -1;
		if (!nav.IsTileLoaded(site.m_Position))
		{
			ai.RequestNavmeshLoad(site.m_Position);
			return 0;
		}
		if (!nav.IsTileValid(site.m_Position))
			return -1;
		vector reachable;
		if (!nav.GetReachablePoint(site.m_Position, 25, reachable))
			return -1;
		float distance = vector.DistanceXZ(site.m_Position, reachable);
		if (distance < 8 || distance > 40)
			return -1;
		if (!nav.IsTileLoaded(reachable))
		{
			ai.RequestNavmeshLoad(reachable);
			return 0;
		}
		if (!nav.IsTileValid(reachable) || !DryFlat(reachable, reachable[1]))
			return -1;
		return 1;
	}

	// Squared camp clearance per indexed building; rebuilt only when the building list changes.
	protected void BuildClearances()
	{
		if (m_aBuildingClearSq.Count() == m_Buildings.Count())
			return;
		INF_ZoneStateSystem zones;
		if (m_Manager)
			zones = m_Manager.INF_GetZoneStates();
		m_aBuildingClearSq.Clear();
		foreach (vector stored : m_Buildings)
		{
			float clearSq = INF_BuildingGrid.CAMP_CLEAR_SQ;
			int kind = INF_BuildingGrid.StoredKind(stored);
			if (kind == INF_BuildingGrid.STORED_SMALL)
			{
				clearSq = INF_BuildingGrid.CAMP_CLEAR_SMALL_SQ;
			}
			else if (zones)
			{
				// A building whose zone holds only 2 AI (one building, or two ruins) may sit near a camp.
				INS_AmbientPatrolZoneState zone = zones.GetCell(INF_BuildingGrid.StoredPosition(stored));
				if (zone && zone.m_iINFTargetAI <= 2)
					clearSq = INF_BuildingGrid.CAMP_CLEAR_LIGHT_SQ;
			}
			m_aBuildingClearSq.Insert(clearSq);
		}
	}

	protected bool HasRoom(vector center)
	{
		if (INF_BuildingGrid.IsExcluded(center))
			return false;
		foreach (vector settlement : m_Settlements)
		{
			if (vector.DistanceSqXZ(center, settlement) < 90000)
				return false;
		}
		BuildClearances();
		foreach (int index, vector building : m_Buildings)
		{
			if (vector.DistanceSqXZ(center, building) < m_aBuildingClearSq[index])
				return false;
		}
		foreach (INF_ForestCampSite site : m_Target)
		{
			if (vector.DistanceSqXZ(center, site.m_Position) < MIN_SPACING * MIN_SPACING)
				return false;
		}
		return true;
	}

	protected void SearchTick()
	{
		int started = System.GetTickCount();
		while (!m_Stopped && !m_DiscoveryFinished && System.GetTickCount() - started < SEARCH_BUDGET_MS)
		{
			SearchStep();
			if (m_NavWaitSince >= 0)
				break;
		}
	}

	// The pool only serves the next start and the mission is already live, so it takes a smaller slice.
	protected void PoolTick()
	{
		int started = System.GetTickCount();
		while (!m_Stopped && m_BuildingPool && System.GetTickCount() - started < POOL_BUDGET_MS)
		{
			SearchStep();
			if (m_NavWaitSince >= 0)
				break;
		}
	}

	protected void StartPoolBuild()
	{
		m_Pool.Clear();
		foreach (INF_ForestCampSite selected : m_Sites)
		{
			INF_ForestCampSite copy = new INF_ForestCampSite();
			copy.m_Key = selected.m_Key;
			copy.m_Center = selected.m_Center;
			copy.m_Position = selected.m_Position;
			copy.m_Yaw = selected.m_Yaw;
			m_Pool.Insert(copy);
		}
		m_Target = m_Pool;
		m_BuildingPool = true;
		m_NavWaitSince = -1;
		m_Attempt = 0;
		GetGame().GetCallqueue().CallLater(PoolTick, 0, true);
	}

	protected void FinishPoolBuild()
	{
		GetGame().GetCallqueue().Remove(PoolTick);
		m_BuildingPool = false;
		m_Target = m_Sites;
		m_TerrainIndex.SaveCandidates(m_Pool);
		m_Manager.INF_OnCampPoolBuilt();
	}

	protected void ConfigureSite(INF_ForestCampSite site)
	{
		site.m_Composition = m_Manager.INF_GetCampComposition();
		site.m_FootprintRadius = m_Manager.INF_GetCampFootprintRadius();
	}

	protected bool IsWaterCell(vector center)
	{
		BaseWorld world = GetGame().GetWorld();
		float ground = world.GetSurfaceY(center[0], center[2]);
		EWaterSurfaceType waterType;
		float lakeArea;
		float water = SCR_WorldTools.GetWaterSurfaceY(world, center, waterType, lakeArea);
		return ground <= Math.Max(world.GetOceanBaseHeight(), water) + 0.5;
	}

	protected void SearchStep()
	{
		if (m_Stopped)
			return;
		if (m_BuildingPool)
		{
			if (m_Index >= m_Keys.Count())
			{
				FinishPoolBuild();
				return;
			}
		}
		else if (m_FromCache && m_Index >= m_Keys.Count() && m_Sites.Count() < m_Manager.INF_GetCampCount())
		{
			Print(string.Format("[INF_ForestCamps] Cached cells gave %1 of %2 camps; searching random map cells for the rest.", m_Sites.Count(), m_Manager.INF_GetCampCount()), LogLevel.WARNING);
			m_FromCache = false;
			m_Index = 0;
			m_Attempt = 0;
			m_NavWaitSince = -1;
			BuildRandomCellOrder();
			return;
		}
		else if (m_Index >= m_Keys.Count() || m_Sites.Count() >= m_Manager.INF_GetCampCount()
			|| GetGame().GetWorld().GetWorldTime() - m_SearchStarted >= 480000)
		{
			GetGame().GetCallqueue().Remove(SearchTick);
			m_DiscoveryFinished = true;
			Print(string.Format("[INF_ForestCamps] Discovery complete: %1 validated camp sites.", m_Sites.Count()));
			Print(string.Format("[INF_ForestCamps] Search diagnostics: cells visited=%1/%2; layouts tested=%3; spatial rejects=%4; terrain rejects=%5; clearance rejects=%6; navigation rejects=%7; navigation timeouts=%8.",
				m_Index, m_Keys.Count(), m_iTestedLayouts, m_iSpatialRejects, m_iTerrainRejects,
				m_iClearanceRejects, m_iNavigationRejects, m_iNavigationTimeouts));
			if (m_Sites.IsEmpty())
				Print("[INF_ForestCamps] No safe woodland sites passed validation; camps will not spawn unchecked.", LogLevel.WARNING);
			m_Manager.INF_FinishCampDiscovery(m_Sites);
			StartLayouts();
			if (!m_FromCache)
				StartPoolBuild();
			return;
		}
		vector cellCenter = m_aKeyCenters[m_Index];
		if (m_Attempt == 0)
		{
			INF_ForestCell cell = m_Cells.Get(m_Keys[m_Index]);
			if (!cell || cell.m_Trees < MIN_TREES || !HasRoom(cellCenter))
			{
				m_iSpatialRejects++;
				NextCell();
				return;
			}
			if (IsWaterCell(cellCenter))
			{
				m_iTerrainRejects++;
				NextCell();
				return;
			}
		}
		INF_ForestCampSite site = new INF_ForestCampSite();
		ConfigureSite(site);
		site.m_Key = m_Keys[m_Index];
		site.m_Center = cellCenter;
		site.m_Center[1] = GetGame().GetWorld().GetSurfaceY(cellCenter[0], cellCenter[2]);
		int row = Math.Floor(m_Attempt / 3.0);
		int offsetX = (m_Attempt - row * 3 - 1) * 15;
		int offsetZ = (row - 1) * 15;
		site.m_Position = site.m_Center + Vector(offsetX, 0, offsetZ);
		site.m_Position[1] = GetGame().GetWorld().GetSurfaceY(site.m_Position[0], site.m_Position[2]);
		if (!HasRoom(site.m_Position))
		{
			m_iSpatialRejects++;
			NextAttempt();
			return;
		}
		site.m_Yaw = (m_Index - Math.Floor(m_Index / 4.0) * 4) * 90;
		m_iTestedLayouts++;
		int footprintFailure = FootprintFailure(site, true);
		if (footprintFailure != 0)
		{
			if (footprintFailure == 1)
				m_iTerrainRejects++;
			else
				m_iClearanceRejects++;
			NextAttempt();
			return;
		}
		int navigation = ValidateNavigation(site);
		if (navigation == 0)
		{
			float now = GetGame().GetWorld().GetWorldTime();
			if (m_NavWaitSince < 0)
				m_NavWaitSince = now;
			if (now - m_NavWaitSince < 20000)
				return;
			m_iNavigationTimeouts++;
			Print("[INF_ForestCamps] Navigation streaming timeout; rejecting a candidate rather than spawning unchecked.");
		}
		if (navigation != 1)
		{
			m_iNavigationRejects++;
			NextAttempt();
			return;
		}
		m_Target.Insert(site);
		NextCell();
	}

	protected void StartLayouts()
	{
		m_DiscoveryFinished = true;
		GetGame().GetCallqueue().CallLater(UpdateLayouts, 1000, true);
		UpdateLayouts();
	}

	protected void UpdateLayouts()
	{
		if (m_Stopped)
			return;
		bool compositionsReady = true;
		foreach (INF_ForestCampSite camp : m_Sites)
		{
			if (camp.m_CompositionReady)
				continue;
			int footprint = 0;
			if (!camp.m_bSaved)
				footprint = FootprintFailure(camp, false, true);
			else if (FootprintFailure(camp, false, true) != 0 && camp.m_sLastFailure == string.Empty)
			{
				camp.m_sLastFailure = "saved";
				Print("[INF_ForestCamps] Saved camp " + camp.m_Key + " has a blocked footprint (" + s_sLastBlocker + "); placing it anyway.", LogLevel.WARNING);
			}
			if (footprint != 0 || !SpawnLayout(camp))
			{
				Cleanup(camp);
				string stage = "layout spawn failed";
				if (footprint != 0)
					stage = string.Format("footprint failed, code %1 (1 terrain, 2 obstructed)", footprint);
				if (footprint == 2 && s_sLastBlocker != string.Empty)
					stage += "; blocked by " + s_sLastBlocker;
				// The same failure repeats every second; only print it when the reason changes.
				string failure = camp.m_Key + " (" + stage + ")";
				if (failure != camp.m_sLastFailure)
				{
					camp.m_sLastFailure = failure;
					Print("[INF_ForestCamps] Static composition not ready: " + failure + "; retrying startup.", LogLevel.ERROR);
				}
				compositionsReady = false;
				continue;
			}
			camp.m_CompositionReady = true;
		}
		if (!compositionsReady)
			return;
		INF_ForestCampRewards.FinishCampObjects();
		if (!INF_ForestCampRewards.AreCachesReady())
			return;
		INS_IntelManager intel = INS_IntelManager.GetInstance();
		if (!intel)
		{
			Print("[INF_ForestCamps] Intel manager missing; static-site startup cannot finish.", LogLevel.ERROR);
			return;
		}
		if (!intel.INF_IsIntelReady())
			return;
		bool complete = true;
		foreach (INF_ForestCampSite site : m_Sites)
		{
			if (site.m_LayoutReady)
				continue;
			if (!BindArsenalSearch(site))
			{
				Print("[INF_ForestCamps] Static camp layout not ready: " + site.m_Key + "; retrying startup placement.", LogLevel.ERROR);
				complete = false;
				continue;
			}
			site.m_LayoutReady = true;
		}
		if (complete)
		{
			m_Manager.INF_StaticCampLayoutsReady();
			if (m_Manager.INF_AreCampsReady())
				GetGame().GetCallqueue().Remove(UpdateLayouts);
		}
	}

	protected void NextAttempt()
	{
		m_NavWaitSince = -1;
		m_Attempt++;
		if (m_Attempt >= 9)
			NextCell();
	}

	protected void NextCell()
	{
		m_Index++;
		m_Attempt = 0;
		m_NavWaitSince = -1;
	}

	static bool SpawnLayout(INF_ForestCampSite site)
	{
		if (!site.m_Props.IsEmpty())
			return true;
		Resource resource = Resource.Load(site.m_Composition);
		if (!resource || !resource.IsValid())
		{
			Print("[INF_ForestCamps] Cannot load configured camp composition: " + site.m_Composition, LogLevel.ERROR);
			return false;
		}
		// Our BuildableComposition_Base override puts INF_CampOwnershipComponent on every buildable composition,
		// so a camp is recognised by being one of these roots, not by that component.
		s_bSpawningCamp = true;
		IEntity prop = INF_Spawn.Prefab(resource, site.m_Position, site.m_Yaw);
		s_bSpawningCamp = false;
		if (!prop)
		{
			Print("[INF_ForestCamps] Camp composition spawn failed.", LogLevel.ERROR);
			return false;
		}
		site.m_Props.Insert(prop);
		CampRoots().Insert(prop);
		if (!PrepareComposition(prop))
		{
			Cleanup(site);
			return false;
		}
		return true;
	}

	static bool PrepareComposition(IEntity entity)
	{
		if (SCR_AIGroup.Cast(entity))
		{
			Print("[INF_ForestCamps] Camp composition contains an AI group; select a static composition so all defenders use the zone budget.", LogLevel.ERROR);
			return false;
		}
		SCR_SpawnPoint spawn = SCR_SpawnPoint.Cast(entity);
		if (spawn)
			spawn.SetSpawnPointEnabled_S(true);
		INF_Persistence.Untrack(entity);
		IEntity child = entity.GetChildren();
		while (child)
		{
			if (!PrepareComposition(child))
				return false;
			child = child.GetSibling();
		}
		return true;
	}

	static INF_ForestCampSearchComponent FindArsenal(IEntity entity)
	{
		if (!entity)
			return null;
		if (entity.FindComponent(SCR_ArsenalComponent))
		{
			INF_ForestCampSearchComponent search = INF_ForestCampSearchComponent.Cast(entity.FindComponent(INF_ForestCampSearchComponent));
			if (search)
				return search;
		}
		IEntity child = entity.GetChildren();
		while (child)
		{
			INF_ForestCampSearchComponent found = FindArsenal(child);
			if (found)
				return found;
			child = child.GetSibling();
		}
		return null;
	}

	static bool BindArsenalSearch(INF_ForestCampSite site)
	{
		foreach (IEntity root : site.m_Props)
		{
			INF_ForestCampSearchComponent search = FindArsenal(root);
			if (search)
			{
				search.BindSite(site.m_RewardID);
				SCR_ArsenalComponent arsenal = SCR_ArsenalComponent.Cast(search.GetOwner().FindComponent(SCR_ArsenalComponent));
				if (arsenal)
					arsenal.SetArsenalSaveType(SCR_EArsenalSaveType.NO_RESTRICTIONS);
				return true;
			}
		}
		Print("[INF_ForestCamps] Camp composition needs an arsenal inheriting ArsenalBox_Base with the camp-search component.", LogLevel.ERROR);
		return false;
	}

	protected void CollectSpawns(IEntity entity, array<SCR_SpawnPoint> spawns)
	{
		if (!entity)
			return;
		SCR_SpawnPoint spawn = SCR_SpawnPoint.Cast(entity);
		if (spawn)
			spawns.Insert(spawn);
		IEntity child = entity.GetChildren();
		while (child)
		{
			CollectSpawns(child, spawns);
			child = child.GetSibling();
		}
	}

	static void SetCampFaction(IEntity entity, Faction faction)
	{
		if (!entity)
			return;
		FactionAffiliationComponent affiliation = FactionAffiliationComponent.Cast(entity.FindComponent(FactionAffiliationComponent));
		if (affiliation && affiliation.GetAffiliatedFaction() != faction)
			affiliation.SetAffiliatedFaction(faction);
		IEntity child = entity.GetChildren();
		while (child)
		{
			SetCampFaction(child, faction);
			child = child.GetSibling();
		}
	}

	// "Camp <callsign>" using a random unused base callsign of the capturing faction; falls back to a number.
	protected string GetCampName(Faction faction, INF_ForestCampSite site)
	{
		string callsign = INF_BaseNames.NextCallsign(faction);
		if (!callsign.IsEmpty())
			return "Camp " + callsign;
		return "Camp " + (Math.Max(m_Sites.Find(site), 0) + 1);
	}

	bool MakeFriendly(INF_ForestCampSite site)
	{
		if (!Replication.IsServer())
			return false;
		if (site.m_Friendly)
			return true;
		Faction faction = m_Manager.INF_GetPlayerFaction();
		if (!faction)
		{
			Print("[INF_ForestCamps] Mission player faction is not configured; camp ownership remains unchanged.", LogLevel.ERROR);
			return false;
		}
		array<SCR_SpawnPoint> spawns = {};
		array<INF_CampOwnershipComponent> ownership = {};
		INF_ForestCampSearchComponent arsenal;
		foreach (IEntity root : site.m_Props)
		{
			INF_CampOwnershipComponent owner;
			if (root)
				owner = INF_CampOwnershipComponent.Cast(root.FindComponent(INF_CampOwnershipComponent));
			if (!owner || !owner.CanBindFaction())
			{
				Print("[INF_ForestCamps] Camp composition needs an authoritative replicated ownership component; objective and spawning remain pending.", LogLevel.ERROR);
				return false;
			}
			ownership.Insert(owner);
			CollectSpawns(root, spawns);
			if (!arsenal)
				arsenal = FindArsenal(root);
		}
		if (!arsenal || spawns.IsEmpty())
		{
			Print("[INF_ForestCamps] Permanent camp needs an arsenal and native spawn point; player spawning remains disabled.", LogLevel.ERROR);
			return false;
		}
		if (!arsenal.BindFriendlyFaction(faction.GetFactionKey()))
			return false;
		foreach (INF_CampOwnershipComponent owner : ownership)
		{
			if (!owner.BindFaction(faction))
				return false;
		}
		string campName = GetCampName(faction, site);
		foreach (SCR_SpawnPoint point : spawns)
		{
			point.SetFaction(faction);
			point.SetSpawnPointName(campName);
			point.SetSpawnPointEnabled_S(true);
		}
		site.m_Friendly = true;
		SpawnService(site);
		m_bServicesPending = true;
		m_ServiceTimer.Reschedule(GetGame().GetWorld().GetWorldTime(), SERVICE_CHECK_MS);
		Print("[INF_ForestCamps] Permanent camp now belongs to " + faction.GetFactionKey() + " with spawning enabled: " + site.m_Key);
		return true;
	}

	// One stand beside the arsenal, facing the camp centre: a vehicle service, or a building service when the patrol
	// manager's m_iINFCampService selects construction. Not persisted itself: the captured camp is, and recreates it.
	protected void SpawnService(INF_ForestCampSite site)
	{
		if (site.m_Service || !site.m_Friendly)
			return;
		INF_ForestCampSearchComponent search;
		foreach (IEntity root : site.m_Props)
		{
			search = FindArsenal(root);
			if (search)
				break;
		}
		if (!search)
			return;
		if (m_Manager.INF_UsesCampConstruction())
			site.m_Service = SpawnStand(site, search.GetOwner(), GetBuildServicePrefab(), BUILD_SERVICE_OFFSETS);
		else
			site.m_Service = SpawnStand(site, search.GetOwner(), SERVICE_PREFAB, SERVICE_OFFSETS);
	}

	protected ResourceName GetBuildServicePrefab()
	{
		Faction faction = m_Manager.INF_GetPlayerFaction();
		string key;
		if (faction)
			key = faction.GetFactionKey();
		if (key == "USSR")
			return BUILD_SERVICE_USSR;
		if (key == "FIA")
			return BUILD_SERVICE_FIA;
		if (key != "US")
			Print("[INF_ForestCamps] No building service for player faction " + key + "; using the US one, which only US players can open.", LogLevel.WARNING);
		return BUILD_SERVICE_US;
	}

	// Offsets run along the arsenal's side axis; with several, the first spot clear of camp props wins, else the last.
	protected IEntity SpawnStand(INF_ForestCampSite site, IEntity arsenal, ResourceName prefab, array<float> offsets)
	{
		Resource resource = Resource.Load(prefab);
		if (!resource || !resource.IsValid())
		{
			Print("[INF_ForestCamps] Cannot load camp service prefab: " + prefab, LogLevel.ERROR);
			return null;
		}
		vector arsenalTransform[4];
		arsenal.GetWorldTransform(arsenalTransform);
		vector position;
		foreach (int i, float offset : offsets)
		{
			position = arsenalTransform[3] + arsenalTransform[0] * offset;
			position[1] = GetGame().GetWorld().GetSurfaceY(position[0], position[2]);
			if (offsets.Count() == 1 || ClearVolume(position, STAND_CLEAR_RADIUS, STAND_CLEAR_HEIGHT, null, true))
				break;
			if (i == offsets.Count() - 1)
				Print("[INF_ForestCamps] No clear spot for camp service " + prefab + " at " + site.m_Key + " (" + s_sLastBlocker + "); using the farthest.", LogLevel.WARNING);
		}
		vector inward = site.m_Position - position;
		IEntity stand = INF_Spawn.Prefab(resource, position, inward.ToYaw());
		if (!stand)
		{
			Print("[INF_ForestCamps] Camp service spawn failed (" + prefab + "): " + site.m_Key, LogLevel.ERROR);
			return null;
		}
		INF_Persistence.Untrack(stand);
		return stand;
	}

	// Zone-loop step: retries every SERVICE_CHECK_MS only while a friendly camp still lacks its service station.
	void StepServices(float now)
	{
		if (m_Stopped || !m_bServicesPending || !m_ServiceTimer.Due(now, SERVICE_CHECK_MS))
			return;
		MaintainServices();
	}

	protected void MaintainServices()
	{
		if (m_Stopped)
			return;
		bool missing;
		foreach (INF_ForestCampSite site : m_Sites)
		{
			if (!site.m_Friendly)
				continue;
			SpawnService(site);
			if (!site.m_Service)
				missing = true;
		}
		if (!missing)
			m_bServicesPending = false;
	}

	static void Cleanup(INF_ForestCampSite site)
	{
		if (site.m_Service)
			SCR_EntityHelper.DeleteEntityAndChildren(site.m_Service);
		site.m_Service = null;
		foreach (IEntity prop : site.m_Props)
		{
			CampRoots().RemoveItem(prop);
			if (prop)
				SCR_EntityHelper.DeleteEntityAndChildren(prop);
		}
		site.m_Props.Clear();
		site.m_LayoutReady = false;
		site.m_CompositionReady = false;
		site.m_Friendly = false;
	}

	array<ref INF_ForestCampSite> GetSites()
	{
		return m_Sites;
	}

	// Sense-check repair for a camp whose composition or arsenal went missing: placed again as at startup, minus the
	// footprint test (its own wreckage or players would block it). A secured camp is handed back to the players.
	bool Rebuild(INF_ForestCampSite site)
	{
		if (m_Stopped || !Replication.IsServer())
			return false;
		bool friendly = site.m_Friendly;
		Cleanup(site);
		if (!SpawnLayout(site))
			return false;
		site.m_CompositionReady = true;
		if (!BindArsenalSearch(site))
			return false;
		site.m_LayoutReady = true;
		return !friendly || MakeFriendly(site);
	}

	void Stop()
	{
		m_Stopped = true;
		GetGame().GetCallqueue().Remove(SearchTick);
		GetGame().GetCallqueue().Remove(PoolTick);
		GetGame().GetCallqueue().Remove(UpdateLayouts);
		foreach (INF_ForestCampSite site : m_Sites)
			Cleanup(site);
	}
}
