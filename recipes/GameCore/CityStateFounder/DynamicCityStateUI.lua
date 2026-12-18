-- Optional InGame context. The frontend owns separate player configurations.
local function sync(id, civ, leader, color)
	local cfg, row = PlayerConfigurations[id], GameInfo.Civilizations[civ]
	if not cfg or not row or GameConfiguration.IsNetworkMultiplayer() ~= false then return false end
	local current, who = cfg:GetCivilizationTypeName(), cfg:GetLeaderTypeName()
	if (current and current ~= civ) or (who and who ~= leader) then return false end
	if not who then cfg:SetLeaderTypeName(leader) end
	if not current then cfg:SetCivilizationTypeName(civ) end
	cfg:SetValue("CIVILIZATION_SHORT_DESCRIPTION", row.Name)
	cfg:SetValue("CIVILIZATION_DESCRIPTION", row.Description)
	cfg:SetValue("CIVILIZATION_ADJECTIVE", row.Adjective)
	cfg:SetLeaderName(row.Name)
	local level = CivilizationLevelTypes.CIVILIZATION_LEVEL_CITY_STATE
	cfg:SetValue("CIVILIZATION_LEVEL_TYPE_NAME", "CIVILIZATION_LEVEL_CITY_STATE")
	cfg:SetValue("CIVILIZATION_LEVEL_TYPE_ID", level)
	if cfg:GetSlotStatus() ~= SlotStatus.SS_COMPUTER then cfg:SetSlotStatus(SlotStatus.SS_COMPUTER) end
	cfg:SetValue("PLAYER_COLOR_TYPE", color)
	UI.RefreshColorSet()
	UI.RebuildColorDB()
	return cfg:GetCivilizationTypeName() == civ and cfg:GetLeaderTypeName() == leader
		and cfg:GetCivilizationLevelTypeID() == level and cfg:GetValue("PLAYER_COLOR_TYPE") == color
		and cfg:GetSlotStatus() == SlotStatus.SS_COMPUTER
end

ExposedMembers.DynamicCityStateSync = sync
ContextPtr:SetShutdown(function()
	if ExposedMembers.DynamicCityStateSync == sync then ExposedMembers.DynamicCityStateSync = nil end
end)
