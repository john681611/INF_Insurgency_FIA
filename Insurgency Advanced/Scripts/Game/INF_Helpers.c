// Spawned entities are rebuilt by the zone systems each session, so the save system must not track them.
class INF_Persistence
{
	static void Untrack(IEntity entity)
	{
		PersistenceSystem persistence = PersistenceSystem.GetInstance();
		if (persistence)
			persistence.StopTracking(entity, true);
	}
}

class INF_Spawn
{
	// Use before spawning an individual character through an API that takes a raw prefab.
	static ResourceName ResolveCharacterPrefab(ResourceName prefab)
	{
		if (prefab.IsEmpty())
			return prefab;
		return SCR_EditableEntityComponentClass.GetRandomVariant(prefab);
	}

	static IEntity Prefab(Resource resource, vector position, float yaw = 0)
	{
		EntitySpawnParams params = new EntitySpawnParams();
		params.TransformMode = ETransformMode.WORLD;
		Math3D.AnglesToMatrix(Vector(yaw, 0, 0), params.Transform);
		params.Transform[3] = position;
		return GetGame().SpawnEntityPrefab(resource, GetGame().GetWorld(), params);
	}
}

class INF_ArrayHelper<Class T>
{
	static void Shuffle(notnull array<T> items)
	{
		for (int i = items.Count() - 1; i > 0; i--)
		{
			int j = Math.RandomInt(0, i + 1);
			T swap = items[i];
			items[i] = items[j];
			items[j] = swap;
		}
	}
}

// Shared day/night check. The answer is cached for CACHE_MS of world time so that bulk callers
// (every zone marker on a map redraw) query the time manager once. Lazy: no timer or frame loop.
class INF_TimeOfDay
{
	protected static const float CACHE_MS = 30000;
	protected static bool s_bNight;
	protected static float s_fCheckedAt = -1;

	static bool IsNight()
	{
		BaseWorld baseWorld = GetGame().GetWorld();
		if (!baseWorld)
			return false;
		float now = baseWorld.GetWorldTime();
		// now < s_fCheckedAt catches a new world, where world time starts again.
		if (s_fCheckedAt >= 0 && now >= s_fCheckedAt && now < s_fCheckedAt + CACHE_MS)
			return s_bNight;

		s_fCheckedAt = now;
		s_bNight = false;
		ChimeraWorld world = ChimeraWorld.CastFrom(baseWorld);
		if (!world)
			return false;
		TimeAndWeatherManagerEntity time = world.GetTimeAndWeatherManager();
		s_bNight = time && time.IsNightHour(time.GetTimeOfTheDay());
		return s_bNight;
	}
}
