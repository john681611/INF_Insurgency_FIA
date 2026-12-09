modded class SCR_MapCampaignUI
{
	override protected void OnTaskAdded(SCR_Task task)
	{
		// The base callback dereferences the local faction, which is absent on dedicated servers.
		if (!SCR_FactionManager.SGetLocalPlayerFaction())
			return;

		super.OnTaskAdded(task);
	}
}
