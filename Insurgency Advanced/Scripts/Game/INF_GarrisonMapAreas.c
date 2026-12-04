enum INF_EGarrisonMapState
{
	DORMANT,
	ACTIVE,
	CLEARED,
	COUNTERATTACK,
	CAPTURING,
	INBOUND,
	SAFE
}

modded class INS_GarrisonEnabledEditorAttribute
{
	override SCR_BaseEditorAttributeVar ReadVariable(Managed item, SCR_AttributesManagerEditorComponent manager)
	{
		if (INF_ZoneEditorContext.Grid(GetGame().GetGameMode()))
			return null;
		return super.ReadVariable(item, manager);
	}
}

modded class INS_GarrisonCacheGroupsEditorAttribute
{
	override SCR_BaseEditorAttributeVar ReadVariable(Managed item, SCR_AttributesManagerEditorComponent manager)
	{
		if (INF_ZoneEditorContext.Grid(GetGame().GetGameMode()))
			return null;
		return super.ReadVariable(item, manager);
	}
}

class INF_GarrisonMapAreaClass : SCR_MapMarkerDotCircleClass
{
}

// Zone areas are redrawn on every map zoom frame (vanilla behaviour). Zones well off screen skip
// that redraw and wait here; panning far enough redraws only those zones. Event-driven: one shared
// pan/zoom/close subscription, no timer or frame loop.
class INF_MapAreaCulling
{
	// Zones within this fraction of the screen's larger side beyond its edge are still drawn.
	static const float MARGIN_FRACTION = 0.5;

	protected static ref INF_MapAreaCulling s_Instance;
	protected ref array<SCR_MapDotCircleHandler> m_aCulled = {};
	protected SCR_MapEntity m_Map;
	protected vector m_vCheckedPan;

	// Fails open (visible) while the map widget has no size yet.
	static bool IsVisible(SCR_MapEntity mapEntity, vector worldPos, float radius)
	{
		CanvasWidget widget = mapEntity.GetMapWidget();
		if (!widget)
			return true;
		float width, height;
		widget.GetScreenSize(width, height);
		if (width <= 0 || height <= 0)
			return true;
		int x, y;
		mapEntity.WorldToScreen(worldPos[0], worldPos[2], x, y, true);
		float reach = radius + Math.Max(width, height) * MARGIN_FRACTION;
		return x + reach >= 0 && x - reach <= width && y + reach >= 0 && y - reach <= height;
	}

	static void Add(SCR_MapDotCircleHandler handler, SCR_MapEntity mapEntity)
	{
		if (!s_Instance)
			s_Instance = new INF_MapAreaCulling();
		s_Instance.Watch(mapEntity);
		s_Instance.m_aCulled.Insert(handler);
	}

	protected void Watch(SCR_MapEntity mapEntity)
	{
		if (m_Map == mapEntity)
			return;
		m_Map = mapEntity;
		m_vCheckedPan = mapEntity.GetCurrentPan();
		// Remove first: the invokers are static and outlive a closed map.
		SCR_MapEntity.GetOnMapPan().Remove(OnPan);
		SCR_MapEntity.GetOnMapPan().Insert(OnPan);
		SCR_MapEntity.GetOnMapZoom().Remove(OnZoom);
		SCR_MapEntity.GetOnMapZoom().Insert(OnZoom);
		SCR_MapEntity.GetOnMapClose().Remove(OnClose);
		SCR_MapEntity.GetOnMapClose().Insert(OnClose);
	}

	// Every zone rechecks itself on zoom, so the pan reference restarts there.
	protected void OnZoom(float ppu)
	{
		if (m_Map)
			m_vCheckedPan = m_Map.GetCurrentPan();
	}

	// A culled zone is over half a screen away; recheck after the view moves half that margin.
	protected void OnPan(float x, float y, bool adjusted)
	{
		if (!m_Map || m_aCulled.IsEmpty())
			return;
		CanvasWidget widget = m_Map.GetMapWidget();
		if (!widget)
			return;
		float width, height;
		widget.GetScreenSize(width, height);
		vector pan = m_Map.GetCurrentPan();
		float step = Math.Max(width, height) * MARGIN_FRACTION * 0.5;
		if (Math.AbsFloat(pan[0] - m_vCheckedPan[0]) < step && Math.AbsFloat(pan[1] - m_vCheckedPan[1]) < step)
			return;

		m_vCheckedPan = pan;
		for (int i = m_aCulled.Count() - 1; i >= 0; i--)
		{
			SCR_MapDotCircleHandler handler = m_aCulled[i];
			if (handler && handler.INF_IsCulled())
			{
				handler.CreateDots();
				if (handler.INF_IsCulled())
					continue;
			}
			if (handler)
				handler.INF_Unlist();
			m_aCulled.Remove(i);
		}
	}

	protected void OnClose(MapConfiguration config)
	{
		foreach (SCR_MapDotCircleHandler handler : m_aCulled)
		{
			if (handler)
				handler.INF_Unlist();
		}
		m_aCulled.Clear();
		m_Map = null;
	}
}

modded class SCR_MapDotCircleHandler
{
	protected CanvasWidget m_INFZoneCanvas;
	protected ref array<ref CanvasWidgetCommand> m_INFZoneCommands = {};
	protected ref PolygonDrawCommand m_INFFill;
	protected ref LineDrawCommand m_INFBorder;
	protected ref LineDrawCommand m_INFHalo;
	protected bool m_bINFCulled;
	protected bool m_bINFListed;

	bool INF_IsCulled()
	{
		return m_bINFCulled;
	}

	void INF_Unlist()
	{
		m_bINFListed = false;
	}

	// Vanilla draws twice here (through OnMapZoom, then CreateDots again); zone areas draw once.
	override void SetMarkerEntity(notnull SCR_MapMarkerEntity marker)
	{
		if (!INF_GarrisonMapArea.Cast(marker))
		{
			super.SetMarkerEntity(marker);
			return;
		}

		m_DotMarkerEnt = SCR_MapMarkerDotCircle.Cast(marker);
		if (!m_MapEnt)
			return;
		OnMapZoom(m_MapEnt.GetCurrentZoom());
		m_MapEnt.GetOnMapZoom().Insert(OnMapZoom);
	}

	override void CreateDots()
	{
		if (!INF_GarrisonMapArea.Cast(m_DotMarkerEnt))
		{
			super.CreateDots();
			return;
		}

		if (!m_wFrame || m_fActualRadius <= 0)
			return;

		if (!m_INFZoneCanvas)
		{
			m_INFZoneCanvas = CanvasWidget.Cast(GetGame().GetWorkspace().CreateWidget(
				WidgetType.CanvasWidgetTypeID, WidgetFlags.VISIBLE | WidgetFlags.IGNORE_CURSOR,
				Color.FromRGBA(255, 255, 255, 255), -1, m_wFrame));
			if (!m_INFZoneCanvas)
			{
				Print("[INF_GarrisonMapAreas] Cannot create the filled map-area canvas.", LogLevel.ERROR);
				return;
			}
		}

		// Hidden rather than left at a stale scale; INF_MapAreaCulling redraws it when in view.
		m_bINFCulled = m_MapEnt && !INF_MapAreaCulling.IsVisible(m_MapEnt, m_DotMarkerEnt.GetWorldPos(), m_fActualRadius);
		m_INFZoneCanvas.SetVisible(!m_bINFCulled);
		if (m_bINFCulled)
		{
			if (!m_bINFListed)
			{
				m_bINFListed = true;
				INF_MapAreaCulling.Add(this, m_MapEnt);
			}
			return;
		}

		// Map zoom and canvas vertices use pixels; FrameSlot uses DPI-scaled layout units.
		float layoutRadius = GetGame().GetWorkspace().DPIUnscale(m_fActualRadius);
		FrameSlot.SetAnchor(m_INFZoneCanvas, 0, 0);
		FrameSlot.SetAlignment(m_INFZoneCanvas, 0, 0);
		FrameSlot.SetPos(m_INFZoneCanvas, -layoutRadius, -layoutRadius);
		FrameSlot.SetSize(m_INFZoneCanvas, layoutRadius * 2, layoutRadius * 2);

		// Read on each existing redraw (map open, zoom, state change); no timer or frame loop.
		bool night = INF_TimeOfDay.IsNight();
		Color base = m_DotMarkerEnt.m_DotColor;
		INF_GarrisonMapArea area = INF_GarrisonMapArea.Cast(m_DotMarkerEnt);

		// Zoom redraws every frame, so the commands and vertex arrays are built once and updated in place.
		if (!m_INFFill)
		{
			m_INFFill = new PolygonDrawCommand();
			m_INFFill.m_Vertices = {0, 0, 0, 0, 0, 0, 0, 0};
			// The outline repeats the first corner to close the square.
			m_INFBorder = new LineDrawCommand();
			m_INFBorder.m_Vertices = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
			// Shares the border's read-only outline.
			m_INFHalo = new LineDrawCommand();
			m_INFHalo.m_Vertices = m_INFBorder.m_Vertices;
			m_INFHalo.m_iColor = Color.FromRGBA(0, 0, 0, 200).PackToInt();
		}
		float diameter = m_fActualRadius * 2;
		INF_SetSquare(m_INFFill.m_Vertices, diameter);
		INF_SetSquare(m_INFBorder.m_Vertices, diameter);

		PolygonDrawCommand fill = m_INFFill;
		fill.m_iColor = base.PackToInt();
		if (night)
			fill.m_iColor = Color.FromRGBA(base.R() * 255, base.G() * 255, base.B() * 255,
				Math.Min(200, base.A() * 255 * 1.6 + 20)).PackToInt();

		// Border: darkened state colour by day; at night the map is shaded, so the border is
		// lightened toward white and thicker.
		LineDrawCommand border = m_INFBorder;
		border.m_iColor = Color.FromRGBA(base.R() * 255 * 0.7, base.G() * 255 * 0.7, base.B() * 255 * 0.7, 255).PackToInt();
		border.m_fWidth = Math.Clamp(m_fActualRadius * 0.01, 0.75, 3);
		if (night)
		{
			border.m_iColor = Color.FromRGBA(127 + base.R() * 128, 127 + base.G() * 128, 127 + base.B() * 128, 255).PackToInt();
			border.m_fWidth = Math.Clamp(m_fActualRadius * 0.02, 1.5, 4);
		}
		m_INFZoneCommands.Clear();
		m_INFZoneCommands.Insert(fill);
		// A stale officer flag must not override a terminal cleared/safe appearance.
		if (area.INF_ShowsOfficerBorder())
		{
			border.m_iColor = Color.FromRGBA(255, 200, 40, 255).PackToInt();
			border.m_fWidth = Math.Clamp(m_fActualRadius * 0.02, 1.5, 5);
			if (night)
			{
				border.m_iColor = Color.FromRGBA(255, 235, 90, 255).PackToInt();
				border.m_fWidth = Math.Clamp(m_fActualRadius * 0.04, 3, 8);
			}
			// Dark outline under the gold line keeps it readable over any map colour.
			LineDrawCommand halo = m_INFHalo;
			halo.m_fWidth = border.m_fWidth + 4;
			m_INFZoneCommands.Insert(halo);
		}
		m_INFZoneCommands.Insert(border);
		m_INFZoneCanvas.SetDrawCommands(m_INFZoneCommands);
	}

	// Corners (0,0) to (size,size); the canvas is placed so (0,0) is the square's corner.
	protected void INF_SetSquare(array<float> vertices, float size)
	{
		vertices[2] = size;
		vertices[4] = size;
		vertices[5] = size;
		vertices[7] = size;
	}

	override void HandlerDeattached(Widget w)
	{
		if (INF_GarrisonMapArea.Cast(m_DotMarkerEnt) && m_MapEnt)
			m_MapEnt.GetOnMapZoom().Remove(OnMapZoom);

		m_INFZoneCanvas = null;
		m_INFZoneCommands.Clear();
		super.HandlerDeattached(w);
	}
}

class INF_GarrisonMapArea : SCR_MapMarkerDotCircle
{
	// One opacity for every live state (active, capturing, inbound, counterattack).
	protected static const int ACTIVE_ALPHA = 160;

	[RplProp(onRplName: "INF_ApplyAppearance")]
	protected float m_fINFZoneRadius;

	[RplProp(onRplName: "INF_ApplyAppearance")]
	protected INF_EGarrisonMapState m_eINFState;

	[RplProp(onRplName: "INF_ApplyAppearance")]
	protected int m_iINFBudget;

	[RplProp(onRplName: "INF_ApplyAppearance")]
	protected bool m_bINFOfficer;

	bool INF_ShowsOfficerBorder()
	{
		return m_bINFOfficer && m_eINFState != INF_EGarrisonMapState.CLEARED
			&& m_eINFState != INF_EGarrisonMapState.SAFE;
	}

	override protected void EOnInit(IEntity owner)
	{
		INF_ApplyAppearance();
		super.EOnInit(owner);

		BaseRplComponent rpl = BaseRplComponent.Cast(FindComponent(BaseRplComponent));
		if (rpl && rpl.IsMaster())
		{
			m_vPos = GetOrigin();
			ClearEventMask(EntityEvent.FRAME);
			rpl.EnableSpatialRelevancy(false);
			Replication.BumpMe();
		}
	}

	// Every zone area is a square of side 2 * radius.
	void INF_SetZoneState(vector center, float radius, INF_EGarrisonMapState state, int budget = 0, bool officer = false)
	{
		if (m_vPos == center && m_fINFZoneRadius == radius && m_eINFState == state && m_iINFBudget == budget && m_bINFOfficer == officer)
			return;

		SetOrigin(center);
		m_vPos = center;
		m_fINFZoneRadius = radius;
		m_eINFState = state;
		m_iINFBudget = budget;
		m_bINFOfficer = officer;
		INF_ApplyAppearance();
		Replication.BumpMe();
	}

	protected void INF_ApplyAppearance()
	{
		m_fRadius = m_fINFZoneRadius;
		switch (m_eINFState)
		{
			case INF_EGarrisonMapState.DORMANT:
				// Stronger garrisons are more opaque: 2 AI is faint but visible, 16 AI stays well below ACTIVE.
				// Linear from 35 at 2 AI (and camp/cache cells, floored to 2) to 100 at 16 AI.
				m_DotColor = Color.FromRGBA(220, 30, 30, 35 + (Math.Clamp(m_iINFBudget, 2, 16) - 2) * 65 / 14);
				break;
			case INF_EGarrisonMapState.ACTIVE:
				m_DotColor = Color.FromRGBA(220, 30, 30, ACTIVE_ALPHA);
				break;
			case INF_EGarrisonMapState.CAPTURING:
				m_DotColor = Color.FromRGBA(255, 220, 40, ACTIVE_ALPHA);
				break;
			case INF_EGarrisonMapState.INBOUND:
				m_DotColor = Color.FromRGBA(155, 90, 180, ACTIVE_ALPHA);
				break;
			case INF_EGarrisonMapState.CLEARED:
				m_DotColor = Color.FromRGBA(30, 190, 60, 64);
				break;
			case INF_EGarrisonMapState.COUNTERATTACK:
				m_DotColor = Color.FromRGBA(255, 145, 20, ACTIVE_ALPHA);
				break;
			case INF_EGarrisonMapState.SAFE:
				m_DotColor = Color.FromRGBA(40, 140, 255, 70);
				break;
		}

		if (!m_wRoot)
			return;

		SCR_MapDotCircleHandler handler = SCR_MapDotCircleHandler.Cast(m_wRoot.FindHandler(SCR_MapDotCircleHandler));
		SCR_MapEntity mapEntity = SCR_MapEntity.GetMapInstance();
		if (handler && mapEntity)
			handler.OnMapZoom(mapEntity.GetCurrentZoom());
	}
}







modded class INS_GarrisonManager
{
	[Attribute("0", UIWidgets.CheckBox, "Show building-grid and camp squares, coloured by zone and counterattack state.")]
	protected bool m_bINFShowZoneAreas;

	protected ref map<string, INF_GarrisonMapArea> m_INFZoneAreas = new map<string, INF_GarrisonMapArea>();
	protected ref array<INF_GarrisonMapArea> m_INFStaleAreas = {};
	protected ref array<string> m_aINFSavedCellKeys = {};
	protected ref Resource m_INFZoneAreaResource;
	protected float m_fINFNextAreaSpawnAttempt;
	protected float m_fINFNextAreaSpawnWarning;
	protected INF_ZoneStateSystem m_INFObservedZones;
	protected ref map<string, INS_AmbientPatrolZoneState> m_INFDirtyAreas = new map<string, INS_AmbientPatrolZoneState>();
	protected bool m_bINFAreaUpdateQueued;

	void INF_BindZoneStates(INF_ZoneStateSystem zones)
	{
		if (!Replication.IsServer() || !m_bINFShowZoneAreas || !zones || zones == m_INFObservedZones)
			return;
		if (m_INFObservedZones)
			m_INFObservedZones.GetOnChanged().Remove(INF_QueueZoneArea);
		m_INFObservedZones = zones;
		zones.GetOnChanged().Insert(INF_QueueZoneArea);
		foreach (INS_AmbientPatrolZoneState state : zones.GetZones())
			INF_QueueZoneArea(state);
	}

	protected void INF_QueueZoneArea(INS_AmbientPatrolZoneState state)
	{
		m_INFDirtyAreas.Set(INF_BuildingGrid.Key(state.m_vCenter), state);
		if (!m_bINFAreaUpdateQueued && m_INFZoneAreaResource)
		{
			m_bINFAreaUpdateQueued = true;
			GetGame().GetCallqueue().CallLater(INF_UpdateZoneAreas, 0, false);
		}
	}

	override void OnGameModeStart()
	{
		if (!INF_UsesBlockControl())
		{
			super.OnGameModeStart();
			return;
		}
		// The inherited component is retained only as the existing map-area host.
		// Do not start upstream garrison discovery, persistence or its spawn queue.
		m_bEnabled = false;

		if (!Replication.IsServer() || !m_bINFShowZoneAreas)
			return;

		m_INFZoneAreaResource = Resource.Load("{6AA19CB200000002}Prefabs/Markers/INF_GarrisonMapArea.et");
		if (!m_INFZoneAreaResource || !m_INFZoneAreaResource.IsValid())
		{
			Print("[INF_GarrisonMapAreas] Cannot load the garrison map-area prefab.", LogLevel.ERROR);
			return;
		}
		INF_RemoveStaleAreas();

		INS_AmbientPatrolManager patrols = INF_ZoneEditorContext.Patrols(GetOwner());
		if (patrols)
			INF_BindZoneStates(patrols.INF_GetZoneStates());
		if (!m_INFDirtyAreas.IsEmpty() && !m_bINFAreaUpdateQueued)
		{
			m_bINFAreaUpdateQueued = true;
			GetGame().GetCallqueue().CallLater(INF_UpdateZoneAreas, 0, false);
		}
	}

	// Areas left over from an earlier session or build would otherwise stay on the map untracked.
	protected void INF_RemoveStaleAreas()
	{
		vector minimum, maximum;
		GetGame().GetWorld().GetBoundBox(minimum, maximum);
		m_INFStaleAreas.Clear();
		GetGame().GetWorld().QueryEntitiesByAABB(minimum, maximum, INF_CollectStaleArea);
		foreach (INF_GarrisonMapArea stale : m_INFStaleAreas)
			SCR_EntityHelper.DeleteEntityAndChildren(stale);
		m_INFStaleAreas.Clear();
	}

	protected bool INF_CollectStaleArea(IEntity entity)
	{
		INF_GarrisonMapArea area = INF_GarrisonMapArea.Cast(entity);
		if (area)
			m_INFStaleAreas.Insert(area);
		return true;
	}

	protected INF_GarrisonMapArea INF_CreateZoneArea(vector center)
	{
		float now = GetGame().GetWorld().GetWorldTime();
		if (now < m_fINFNextAreaSpawnAttempt)
			return null;
		IEntity entity = INF_Spawn.Prefab(m_INFZoneAreaResource, center);
		INF_GarrisonMapArea area = INF_GarrisonMapArea.Cast(entity);
		if (!area)
		{
			if (entity)
				SCR_EntityHelper.DeleteEntityAndChildren(entity);
			m_fINFNextAreaSpawnAttempt = now + 5000;
			if (now >= m_fINFNextAreaSpawnWarning)
			{
				Print("[INF_GarrisonMapAreas] Failed to spawn a map area; retrying while existing areas continue updating.", LogLevel.ERROR);
				m_fINFNextAreaSpawnWarning = now + 30000;
			}
		}

		return area;
	}

	// Blue squares for every grid cell a safe zone excludes; static map decoration, not tracked as zones.
	void INF_ShowSafeZones()
	{
		if (!Replication.IsServer() || !m_bINFShowZoneAreas || !m_INFZoneAreaResource)
			return;
		array<INS_SafeZone> safeZones = {};
		INS_SafeZone.CollectZones(safeZones);
		foreach (INS_SafeZone safeZone : safeZones)
		{
			if (!safeZone.GetOwner())
				continue;
			vector origin = safeZone.GetOwner().GetOrigin();
			float radius = safeZone.GetRadius();
			int minX = INF_BuildingGrid.CellIndex(origin[0] - radius);
			int maxX = INF_BuildingGrid.CellIndex(origin[0] + radius);
			int minZ = INF_BuildingGrid.CellIndex(origin[2] - radius);
			int maxZ = INF_BuildingGrid.CellIndex(origin[2] + radius);
			for (int x = minX; x <= maxX; x++)
			{
				for (int z = minZ; z <= maxZ; z++)
				{
					vector center = Vector(x * INF_BuildingGrid.SIZE + INF_BuildingGrid.HALF, 0,
						z * INF_BuildingGrid.SIZE + INF_BuildingGrid.HALF);
					string key = "safe:" + x.ToString() + ":" + z.ToString();
					if (m_INFZoneAreas.Contains(key) || !INF_BuildingGrid.Overlaps(center, origin, radius))
						continue;
					center[1] = GetGame().GetWorld().GetSurfaceY(center[0], center[2]);
					INF_GarrisonMapArea area = INF_CreateZoneArea(center);
					if (!area)
					{
						INF_QueueStaticAreaRetry();
						return;
					}
					m_INFZoneAreas.Set(key, area);
					area.INF_SetZoneState(center, INF_BuildingGrid.HALF, INF_EGarrisonMapState.SAFE);
				}
			}
		}
	}

	protected void INF_QueueStaticAreaRetry()
	{
		GetGame().GetCallqueue().Remove(INF_RetryStaticAreas);
		GetGame().GetCallqueue().CallLater(INF_RetryStaticAreas, 5000, false);
	}

	protected void INF_RetryStaticAreas()
	{
		INF_ShowSafeZones();
		INF_ShowSavedCells(m_aINFSavedCellKeys);
	}

	// Green markers for saved secured cells that have no zone; they are not tracked as zones.
	void INF_ShowSavedCells(array<string> keys)
	{
		if (!Replication.IsServer() || !m_bINFShowZoneAreas || !m_INFZoneAreaResource)
			return;
		if (keys != m_aINFSavedCellKeys)
			m_aINFSavedCellKeys.Copy(keys);
		foreach (string key : keys)
		{
			if (m_INFZoneAreas.Contains(key))
				continue;
			array<string> parts = {};
			key.Split(":", parts, false);
			vector center = Vector(parts[0].ToInt() * INF_BuildingGrid.SIZE + INF_BuildingGrid.HALF, 0,
				parts[1].ToInt() * INF_BuildingGrid.SIZE + INF_BuildingGrid.HALF);
			center[1] = GetGame().GetWorld().GetSurfaceY(center[0], center[2]);
			INF_GarrisonMapArea area = INF_CreateZoneArea(center);
			if (!area)
			{
				INF_QueueStaticAreaRetry();
				return;
			}
			m_INFZoneAreas.Set(key, area);
			area.INF_SetZoneState(center, INF_BuildingGrid.HALF, INF_EGarrisonMapState.CLEARED);
		}
	}

	protected void INF_UpdateZoneAreas()
	{
		m_bINFAreaUpdateQueued = false;
		if (!Replication.IsServer() || !m_INFZoneAreaResource)
			return;
		int processed;
		for (int i = m_INFDirtyAreas.Count() - 1; i >= 0 && processed < 64; i--)
		{
			string key = m_INFDirtyAreas.GetKey(i);
			INS_AmbientPatrolZoneState state = m_INFDirtyAreas.GetElement(i);
			INF_GarrisonMapArea area = m_INFZoneAreas.Get(key);
			if (!area)
			{
				area = INF_CreateZoneArea(state.m_vCenter);
				if (!area)
					break;
				m_INFZoneAreas.Set(key, area);
			}
			INF_EGarrisonMapState appearance = INF_EGarrisonMapState.DORMANT;
			if (state.m_bINFAttackPending || state.m_bINFAttackActive)
				appearance = INF_EGarrisonMapState.COUNTERATTACK;
			else if (state.m_bINFPermanent)
				appearance = INF_EGarrisonMapState.CLEARED;
			else if (state.INF_IsCapturing())
				appearance = INF_EGarrisonMapState.CAPTURING;
			else if (state.m_bINFInboundWaiting)
				appearance = INF_EGarrisonMapState.INBOUND;
			else if (state.m_bActive)
				appearance = INF_EGarrisonMapState.ACTIVE;
			area.INF_SetZoneState(state.m_vCenter, INF_BuildingGrid.HALF, appearance, state.m_iINFTargetAI, state.m_bINFOfficer);
			m_INFDirtyAreas.Remove(key);
			processed++;
		}
		if (!m_INFDirtyAreas.IsEmpty())
		{
			int delay = 50;
			if (processed < 64)
				delay = 5000;
			m_bINFAreaUpdateQueued = true;
			GetGame().GetCallqueue().CallLater(INF_UpdateZoneAreas, delay, false);
		}
	}

	protected void INF_ClearZoneAreas()
	{
		GetGame().GetCallqueue().Remove(INF_UpdateZoneAreas);
		GetGame().GetCallqueue().Remove(INF_RetryStaticAreas);
		if (m_INFObservedZones)
			m_INFObservedZones.GetOnChanged().Remove(INF_QueueZoneArea);
		m_INFObservedZones = null;
		m_INFDirtyAreas.Clear();
		m_bINFAreaUpdateQueued = false;
		foreach (string key, INF_GarrisonMapArea area : m_INFZoneAreas)
		{
			if (area)
				SCR_EntityHelper.DeleteEntityAndChildren(area);
		}

		m_INFZoneAreas.Clear();
	}

	override void OnGameModeEnd(SCR_GameModeEndData data)
	{
		if (!INF_UsesBlockControl())
		{
			super.OnGameModeEnd(data);
			return;
		}
		INF_ActivationPolicy.Reset();
		INF_ClearZoneAreas();
	}

	void ~INS_GarrisonManager()
	{
		if (GetGame())
			INF_ClearZoneAreas();
	}

	protected bool INF_UsesBlockControl()
	{
		INS_AmbientPatrolManager patrols = INF_ZoneEditorContext.Patrols(GetOwner());
		return patrols && patrols.INF_UsesBuildingGrid();
	}

	override void SetEnabled(bool bEnabled)
	{
		if (!INF_UsesBlockControl())
		{
			super.SetEnabled(bEnabled);
			return;
		}
		m_bEnabled = false;
		if (bEnabled && Replication.IsServer())
			Print("[INF_BuildingGrid] Garrison activation is retired; use building-grid settings.", LogLevel.WARNING);
	}
}
