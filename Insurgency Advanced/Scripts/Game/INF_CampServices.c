// Built services at our base markers (secured camps and player-built bases), shown with the Conflict base service panel.
// Server: services report when they come online or go away; each spawn point gets a replicated bitmask of service types.
// Client: hovering a base marker shows the vanilla service icons, lit for the services that are built.
// Event-driven only: no polling, frame events or call-queue loops.

modded class SCR_ServicePointComponent
{
	override void SetServiceState(SCR_EServicePointStatus state)
	{
		super.SetServiceState(state);
		INF_CampServices.ServiceChanged(this, state == SCR_EServicePointStatus.ONLINE);
	}

	override void OnDelete(IEntity owner)
	{
		INF_CampServices.ServiceChanged(this, false);
		super.OnDelete(owner);
	}
}

modded class SCR_SpawnPoint
{
	// Bitmask of SCR_EServicePointType built near this spawn point; set by INF_CampServices on the server.
	[RplProp()]
	protected int m_iINFServices;

	void INF_SetServices(int mask)
	{
		if (mask == m_iINFServices)
			return;
		m_iINFServices = mask;
		Replication.BumpMe();
	}

	int INF_GetServices()
	{
		return m_iINFServices;
	}

	override void EOnInit(IEntity owner)
	{
		super.EOnInit(owner);
		// Saved services can load before a camp or base exists again, so a new spawn point counts what is already there.
		INF_CampServices.SpawnPointAdded(this);
	}

	// Vanilla calls this on init and whenever the faction changes, so an unnamed base is named once it has a faction.
	override protected void OnSetFactionKey()
	{
		super.OnSetFactionKey();
		if (Replication.IsServer())
			INF_NameUnnamedBase();
	}

	// Player-built bases have no name, so give them "Base <callsign>" from the pool camps use.
	protected void INF_NameUnnamedBase()
	{
		if (!GetSpawnPointName().IsEmpty() || SCR_PlayerSpawnPoint.Cast(this))
			return;
		FactionManager factionManager = GetGame().GetFactionManager();
		if (!factionManager)
			return;
		Faction faction = factionManager.GetFactionByKey(GetFactionKey());
		if (!faction)
			return;
		// Camps are named when secured, and command posts belong to a campaign base.
		if (INF_ForestCamps.IsCampEntity(this))
			return;
		IEntity ancestor = GetParent();
		while (ancestor)
		{
			if (ancestor.FindComponent(SCR_CampaignMilitaryBaseComponent))
				return;
			ancestor = ancestor.GetParent();
		}
		string callsign = INF_BaseNames.NextCallsign(faction);
		if (!callsign.IsEmpty())
			SetSpawnPointName("Base " + callsign);
	}
}

class INF_CampServices
{
	// Players can only build inside the building stand's radius, and camps are hundreds of metres apart.
	static const float BASE_RADIUS = 160;
	protected static ref array<SCR_ServicePointComponent> s_aServices;

	protected static array<SCR_ServicePointComponent> Services()
	{
		if (!s_aServices)
			s_aServices = {};
		return s_aServices;
	}

	static void ServiceChanged(SCR_ServicePointComponent service, bool online)
	{
		if (!service || !Replication.IsServer())
			return;
		// Only real service buildings count. Arsenal boxes (ammo, medical, repair) are services to vanilla, so a loose
		// medical box would light the field hospital; a built field hospital also has its medical tent.
		IEntity owner = service.GetOwner();
		if (owner && owner.FindComponent(SCR_ArsenalComponent))
			return;
		array<SCR_ServicePointComponent> services = Services();
		int index = services.Find(service);
		if (online == (index >= 0))
			return;
		if (online)
			services.Insert(service);
		else
			services.Remove(index);
		// Only spawn points within reach of this service can change.
		array<SCR_SpawnPoint> points = SCR_SpawnPoint.GetSpawnPoints();
		if (!points || !owner)
			return;
		vector origin = owner.GetOrigin();
		float radiusSq = BASE_RADIUS * BASE_RADIUS;
		foreach (SCR_SpawnPoint point : points)
		{
			if (point && vector.DistanceSqXZ(point.GetOrigin(), origin) <= radiusSq)
				Count(point);
		}
	}

	static void SpawnPointAdded(SCR_SpawnPoint point)
	{
		if (Replication.IsServer())
			Count(point);
	}

	protected static void Count(SCR_SpawnPoint point)
	{
		// Personal spawn points follow a player and are not a base.
		if (!point || SCR_PlayerSpawnPoint.Cast(point))
			return;
		array<SCR_ServicePointComponent> services = Services();
		vector center = point.GetOrigin();
		float radiusSq = BASE_RADIUS * BASE_RADIUS;
		int mask;
		for (int index = services.Count() - 1; index >= 0; index--)
		{
			SCR_ServicePointComponent service = services[index];
			if (!service || !service.GetOwner())
			{
				services.Remove(index);
				continue;
			}
			if (vector.DistanceSqXZ(service.GetOwner().GetOrigin(), center) <= radiusSq)
				mask = mask | (1 << service.GetType());
		}
		point.INF_SetServices(mask | CampServices(point));
	}

	// Every camp has an arsenal (an arsenal box, which is otherwise not counted), and in vehicle mode a vehicle stand.
	protected static int CampServices(SCR_SpawnPoint point)
	{
		if (!INF_ForestCamps.IsCampEntity(point))
			return 0;
		int mask = 1 << SCR_EServicePointType.ARMORY;
		INS_AmbientPatrolManager patrols = INF_ZoneEditorContext.Patrols(GetGame().GetGameMode());
		if (patrols && !patrols.INF_UsesCampConstruction())
			mask = mask | (1 << SCR_EServicePointType.LIGHT_VEHICLE_DEPOT);
		return mask;
	}
}

// Reuses the Conflict base service panel and icon list; only the data source is ours.
class INF_CampServicePanel
{
	static const ResourceName LAYOUT = "{14E86B20D0ED993F}UI/layouts/Campaign/ServiceContainer.layout";
	static const ResourceName ICONS = "{0DBF4B0B6DFDF109}Configs/Map/BaseServiceIcons.conf";
	static const int SERVICE_SLOTS = 9;
	static const float PANEL_GAP = 4;
	protected static ref INF_CampServicePanel s_Instance;
	protected ref array<ref SCR_BaseServiceIconInfo> m_aIcons = {};
	// Our base markers and the spawn point each one stands for; rebuilt with the markers.
	protected ref map<SCR_MapMarkerBase, SCR_SpawnPoint> m_mBases = new map<SCR_MapMarkerBase, SCR_SpawnPoint>();
	protected Widget m_wPanel;
	protected Widget m_wAnchor;
	// The panel's icon buttons and the service type each shows; images are set once when the panel is created.
	protected ref array<SCR_ButtonImageComponent> m_aImages = {};
	protected ref array<int> m_aImageTypes = {};

	protected static INF_CampServicePanel Get()
	{
		if (!s_Instance)
			s_Instance = new INF_CampServicePanel();
		return s_Instance;
	}

	static void RegisterBase(SCR_MapMarkerBase marker, SCR_SpawnPoint point)
	{
		if (marker && point)
			Get().m_mBases.Set(marker, point);
	}

	static void ClearBases()
	{
		if (s_Instance)
			s_Instance.m_mBases.Clear();
		Hide();
	}

	static void Show(SCR_MapMarkerBase marker)
	{
		if (!marker || !s_Instance)
			return;
		SCR_SpawnPoint point = s_Instance.m_mBases.Get(marker);
		if (point)
			s_Instance.Open(marker.GetRootWidget(), point.INF_GetServices());
	}

	// The respawn menu draws its own spawn point icons instead of our base markers.
	static void ShowForSpawnPoint(Widget anchor, SCR_SpawnPoint point)
	{
		// Personal spawn points follow a player and are not a base.
		if (!anchor || !point || SCR_PlayerSpawnPoint.Cast(point))
			return;
		Get().Open(anchor, point.INF_GetServices());
	}

	static void Hide()
	{
		if (!s_Instance || !s_Instance.m_wPanel || !s_Instance.m_wPanel.IsVisible())
			return;
		s_Instance.Follow(false);
		s_Instance.m_wPanel.SetVisible(false);
	}

	void INF_CampServicePanel()
	{
		Resource holder = BaseContainerTools.LoadContainer(ICONS);
		if (!holder || !holder.IsValid())
		{
			Print("[INF_CampServices] Cannot load the vanilla base service icon list: " + ICONS, LogLevel.ERROR);
			return;
		}
		SCR_BaseServiceIconList list = SCR_BaseServiceIconList.Cast(BaseContainerTools.CreateInstanceFromContainer(holder.GetResource().ToBaseContainer()));
		if (list)
			list.GetIconList(m_aIcons);
	}

	protected void Open(Widget anchor, int mask)
	{
		SCR_MapEntity mapEntity = SCR_MapEntity.GetMapInstance();
		if (!anchor || !mapEntity || !mapEntity.GetMapMenuRoot())
			return;
		if (!m_wPanel && !Create(mapEntity))
			return;
		foreach (int iconIndex, SCR_ButtonImageComponent image : m_aImages)
			image.SetEnabled((mask & (1 << m_aImageTypes[iconIndex])) != 0);
		m_wAnchor = anchor;
		PlaceUnderAnchor();
		m_wPanel.SetVisible(true);
		// Hovering also reveals the marker's type labels; place again once they have been laid out.
		QueuePlacement();
		Follow(true);
	}

	// While shown, follow the marker as the map pans or zooms. Markers move in the frame after these events.
	protected void Follow(bool follow)
	{
		GetGame().GetCallqueue().Remove(PlaceUnderAnchor);
		SCR_MapEntity.GetOnMapPan().Remove(OnMapPan);
		SCR_MapEntity.GetOnMapZoom().Remove(OnMapZoom);
		if (!follow)
			return;
		SCR_MapEntity.GetOnMapPan().Insert(OnMapPan);
		SCR_MapEntity.GetOnMapZoom().Insert(OnMapZoom);
	}

	protected void OnMapPan(float x, float y, bool adjusted)
	{
		QueuePlacement();
	}

	protected void OnMapZoom(float pixelPerUnit)
	{
		QueuePlacement();
	}

	protected void QueuePlacement()
	{
		GetGame().GetCallqueue().Remove(PlaceUnderAnchor);
		GetGame().GetCallqueue().CallLater(PlaceUnderAnchor, 0, false);
	}

	// Centred under the marker and its labels, like the service row under a Conflict base icon.
	protected void PlaceUnderAnchor()
	{
		if (!m_wPanel || !m_wAnchor)
			return;
		float x;
		float y;
		float width;
		float height;
		m_wAnchor.GetScreenPos(x, y);
		m_wAnchor.GetScreenSize(width, height);
		WorkspaceWidget workspace = GetGame().GetWorkspace();
		FrameSlot.SetAlignment(m_wPanel, 0.5, 0);
		FrameSlot.SetPos(m_wPanel, workspace.DPIUnscale(x + width * 0.5), workspace.DPIUnscale(y + height) + PANEL_GAP);
	}

	protected bool Create(SCR_MapEntity mapEntity)
	{
		m_wPanel = GetGame().GetWorkspace().CreateWidgets(LAYOUT, mapEntity.GetMapMenuRoot());
		if (!m_wPanel)
		{
			Print("[INF_CampServices] Cannot create the vanilla service panel: " + LAYOUT, LogLevel.ERROR);
			return false;
		}
		FrameSlot.SetSizeToContent(m_wPanel, true);
		m_wPanel.SetZOrder(100);
		m_wPanel.SetFlags(WidgetFlags.IGNORE_CURSOR);
		// The same overrides Conflict's BaseElement.layout applies when it embeds this panel under a base icon:
		// height follows the content and the top padding no longer reserves room for a base icon.
		SizeLayoutWidget size = SizeLayoutWidget.Cast(m_wPanel.FindAnyWidget("DialogSizeOverlay"));
		if (size)
		{
			size.EnableHeightOverride(false);
			size.SetMinDesiredWidth(80);
			size.EnableMinDesiredHeight(true);
			size.SetMinDesiredHeight(20);
		}
		Widget content = m_wPanel.FindAnyWidget("VerticalLayout0");
		if (content)
			OverlaySlot.SetPadding(content, 10, 8, 10, 8);
		// The marker already shows the base name; the task and supply rows are Conflict-only.
		array<string> unused = {"BaseNameFrameDialog", "Objectives", "InfoLayout"};
		foreach (string widgetName : unused)
		{
			Widget part = m_wPanel.FindAnyWidget(widgetName);
			if (part)
				part.SetVisible(false);
		}
		m_aImages.Clear();
		m_aImageTypes.Clear();
		for (int slot = 0; slot < SERVICE_SLOTS; slot++)
		{
			Widget button = m_wPanel.FindAnyWidget("Service" + slot.ToString());
			if (!button)
				continue;
			SCR_ButtonImageComponent image = SCR_ButtonImageComponent.Cast(button.FindHandler(SCR_ButtonImageComponent));
			button.SetVisible(image && slot < m_aIcons.Count());
			if (!button.IsVisible())
				continue;
			SCR_BaseServiceIconInfo info = m_aIcons[slot];
			image.SetImage(info.GetImageSet(), info.GetIconName());
			m_aImages.Insert(image);
			m_aImageTypes.Insert(info.GetServicePointType());
		}
		SCR_MapEntity.GetOnMapClose().Insert(OnMapClose);
		return true;
	}

	protected void OnMapClose(MapConfiguration config)
	{
		SCR_MapEntity.GetOnMapClose().Remove(OnMapClose);
		Follow(false);
		if (m_wPanel)
			m_wPanel.RemoveFromHierarchy();
		m_wPanel = null;
		m_wAnchor = null;
		m_aImages.Clear();
		m_aImageTypes.Clear();
	}
}

modded class SCR_MapMarkerWidgetComponent
{
	override bool OnMouseEnter(Widget w, int x, int y)
	{
		bool handled = super.OnMouseEnter(w, x, y);
		if (m_bIsEventListening && m_MarkerObject)
			INF_CampServicePanel.Show(m_MarkerObject);
		return handled;
	}

	override bool OnMouseLeave(Widget w, Widget enterW, int x, int y)
	{
		INF_CampServicePanel.Hide();
		return super.OnMouseLeave(w, enterW, x, y);
	}
}

modded class SCR_MapUISpawnPoint
{
	override bool OnMouseEnter(Widget w, int x, int y)
	{
		bool handled = super.OnMouseEnter(w, x, y);
		INF_CampServicePanel.ShowForSpawnPoint(m_wRoot, m_SpawnPoint);
		return handled;
	}

	override bool OnMouseLeave(Widget w, Widget enterW, int x, int y)
	{
		INF_CampServicePanel.Hide();
		return super.OnMouseLeave(w, enterW, x, y);
	}
}
