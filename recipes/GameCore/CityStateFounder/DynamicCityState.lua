-- Gameplay only. See LICENSE.txt for the original CityStateFounder routines.
if DynamicCityStateFound ~= nil then return end
local native = DynamicCityStateNative
local level = "CIVILIZATION_LEVEL_CITY_STATE"
local prefix = "DynamicCityState_Slot_"
local busy = false

local function DCS_IdentityTexts(iCs)
	local cfg = PlayerConfigurations[iCs];
	local row = cfg and GameInfo.Civilizations[cfg:GetCivilizationTypeName()];
	if row == nil or row.StartingCivilizationLevelType ~= "CIVILIZATION_LEVEL_CITY_STATE" then return nil; end
	return {ShortName=row.Name, Description=row.Description, Adjective=row.Adjective};
end

local function DCS_EnsureIdentityText(iCs)
	local text = DCS_IdentityTexts(iCs);
	if text == nil or native == nil or native.SetCityStateIdentityText == nil then return false; end
	local ok, result = pcall(native.SetCityStateIdentityText, iCs, text.ShortName, text.Description, text.Adjective);
	local cfg = PlayerConfigurations[iCs];
	return ok and result == 1 and cfg:GetCivilizationShortDescription() == text.ShortName and
		cfg:GetCivilizationDescription() == text.Description;
end

local function DCS_EnsureCityStateDefense(iCs, pCity)
	local p = Players[iCs];
	local warrior = GameInfo.Units["UNIT_WARRIOR"];
	local floor = warrior and warrior.Combat;
	if p == nil or pCity == nil or pCity:GetOwner() ~= iCs or
	   type(floor) ~= "number" or floor <= 0 then return false; end
	local cfg = PlayerConfigurations[iCs];
	if cfg == nil or cfg:GetCivilizationLevelTypeName() ~= "CIVILIZATION_LEVEL_CITY_STATE" then return false; end
	local ok, defense = pcall(function()
		-- Official BlackDeathScenario.lua:121-126 sets this same minimum
		-- trained strength for city defenses. The engine keeps the maximum;
		-- this never lowers advanced players' history or adds a fake unit.
		p:GetStats():UpdateMaxMeleeStrengthTrained(floor);
		return pCity:GetDistricts():GetDistrictAtLocation(pCity:GetX(), pCity:GetY()):GetDefenseStrength();
	end);
	if not ok or type(defense) ~= "number" or defense < 0 then return false; end

	return true;
end

local function DCS_ExpectedAbilityRoots(iCs)
	local cfg = PlayerConfigurations[iCs];
	if cfg == nil or cfg:GetCivilizationLevelTypeName() ~= "CIVILIZATION_LEVEL_CITY_STATE" or
	   GameInfo.LeaderTraits == nil or GameInfo.CivilizationTraits == nil or
	   GameInfo.TraitModifiers == nil then return nil; end
	local traits, visited, roots = {}, {}, {};
	local leader = cfg:GetLeaderTypeName();
	for depth = 1, 32 do
		if leader == nil then break; end
		if visited[leader] then return nil; end
		visited[leader] = true;
		local row = GameInfo.Leaders[leader];
		if row == nil then return nil; end
		for trait in GameInfo.LeaderTraits() do
			if trait.LeaderType == leader then traits[trait.TraitType] = true; end
		end
		leader = row.InheritFrom;
	end
	if leader ~= nil then return nil; end
	local civ = cfg:GetCivilizationTypeName();
	for trait in GameInfo.CivilizationTraits() do
		if trait.CivilizationType == civ then traits[trait.TraitType] = true; end
	end
	for modifier in GameInfo.TraitModifiers() do
		if traits[modifier.TraitType] then roots[modifier.ModifierId] = true; end
	end
	if next(roots) == nil then return nil; end
	return roots;
end

local function DCS_EnsureCityStateAbilities(iCs)
	if GameEffects == nil or GameEffects.GetModifiers == nil or native == nil or
	   native.PublishCityStateReady == nil then return false; end
	local roots = DCS_ExpectedAbilityRoots(iCs);
	if roots == nil then return false; end
	local function readRoots()
		local counts, present, expected = {}, 0, 0;
		for id in pairs(roots) do expected = expected + 1; counts[id] = 0; end
		for _, id in pairs(GameEffects.GetModifiers()) do
			local owner = GameEffects.GetModifierOwner(id);
			if GameEffects.GetObjectType(owner) == "LOC_MODIFIER_OBJECT_PLAYER" and
			   GameEffects.GetObjectsPlayerId(owner) == iCs then
				local def = GameEffects.GetModifierDefinition(id);
				if def and roots[def.Id] then counts[def.Id] = counts[def.Id] + 1; end
			end
		end
		local complete = true;
		for _, count in pairs(counts) do
			present = present + count;
			if count ~= 1 then complete = false; end
		end
		return complete, present, expected;
	end
	local complete, present = readRoots();
	if complete then return true; end
	-- Official notification has several subscribers. Never replay it over a
	-- partial/duplicated root set, or after an uncertain dispatch: this could
	-- duplicate unrelated persistent modifiers. A property alone is not proof.
	local key = "DynamicCityState_AbilityReadyAttempted_" .. tostring(iCs);
	if present ~= 0 or Game:GetProperty(key) then return false; end
	Game:SetProperty(key, true);
	pcall(native.PublishCityStateReady, iCs);
	complete = readRoots();
	return complete;
end

-- The official conversion chain assembles transient AI turn tasks after
-- city creation. Ability notification and HasMet do not build these tasks.
-- The XP2 worker appends: never replay over a partial/nonempty state,
-- or after an uncertain attempt. Load already rebuilds a complete task set.
local function registered(iCs)
	local ok, s = pcall(native.GetPlayerSnapshot, iCs);
	if not ok or type(s) ~= "table" or s.read_status ~= 0 or
	   s.global_read_status ~= 0 or s.city_state_read_status ~= 0 or
	   s.global_bad_member_pointer_count ~= 0 or s.global_bad_member_id_count ~= 0 or
	   s.city_state_bad_member_pointer_count ~= 0 or s.city_state_bad_member_id_count ~= 0 or
	   s.global_target_pointer_hits ~= 2 or s.global_target_slot_hits ~= 3 or
	   s.city_state_target_pointer_hits ~= 2 or s.city_state_target_slot_hits ~= 3 or
	   s.global_list_state ~= 5 or s.city_state_list_state ~= 5 or
	   s.target_slot ~= iCs or s.target_slot_valid ~= 1 or s.target_pointer_found ~= 1 or
	   s.target_slot_id_read ~= 1 or s.target_slot_id ~= iCs or
	   s.target_initialized_read ~= 1 or s.target_initialized ~= 1 or
	   s.target_alive_read ~= 1 or s.target_alive ~= 1 then return nil; end
	return s
end

local function readTasks(iCs)
	local s = registered(iCs)
	if not s or s.target_turn_tasks_read ~= 1 or s.owner_matches ~= 1 then return nil end
	local sizes = {s.target_turn_tasks_a_size, s.target_turn_tasks_b_size, s.target_turn_tasks_c_size};
	local caps = {s.target_turn_tasks_a_capacity, s.target_turn_tasks_b_capacity, s.target_turn_tasks_c_capacity};
	for i = 1, 3 do
		if type(sizes[i]) ~= "number" or type(caps[i]) ~= "number" or
		   sizes[i] < 0 or sizes[i] % 1 ~= 0 or caps[i] % 1 ~= 0 or
		   sizes[i] > caps[i] or caps[i] > 256 then return nil; end
	end
	return sizes;
end

local function DCS_EnsureCityStateTurnTasks(iCs)
	local sizes = readTasks(iCs);
	if not sizes then return false; end
	local function complete(s)
		return s and s[1] == 15 and s[2] == 6 and s[3] == 3;
	end
	if complete(sizes) then return true; end
	local key = "DynamicCityState_TurnTasksAttempted_" .. tostring(iCs);
	if sizes[1] ~= 0 or sizes[2] ~= 0 or sizes[3] ~= 0 or Game:GetProperty(key) then return false; end
	Game:SetProperty(key, true);
	pcall(native.InitializeCityStateTurnTasks, iCs);
	return complete(readTasks(iCs)) == true;
end

local function valid(n, limit)
	return type(n) == "number" and n >= 0 and n < limit and n == math.floor(n)
end

local function empty(id, cfg)
	return cfg and not Game:GetProperty(prefix .. id)
		and cfg:GetCivilizationTypeName() == nil and cfg:GetLeaderTypeName() == nil
		and cfg:GetCivilizationLevelTypeName() == nil and native.GetNativeSlotStatus(id) == 2
		and not native.HasGamePlayer(id)
end

local function selectSlot(civ, leader)
	local closed
	for id = 0, 61 do
		local cfg = PlayerConfigurations[id]
		if cfg and not Game:GetProperty(prefix .. id) then
			if cfg:GetCivilizationTypeName() == civ and cfg:GetLeaderTypeName() == leader
				and cfg:GetCivilizationLevelTypeName() == level
				and native.GetNativeSlotStatus(id) == 5 and not native.HasGamePlayer(id) then
				return id, false
			end
			if not closed and empty(id, cfg) then closed = id end
		end
	end
	return closed, true
end

local function free(actor, x, y)
	local plot = Map.GetPlot(x, y)
	return plot and plot:GetOwner() == -1 and plot:GetUnitCount() == 0
		and Cities.GetCityInPlot(x, y) == nil
		and actor:GetCities():IsValidFoundLocation(x, y) == true
end

local function ready(id, city, actor)
	if not DCS_EnsureCityStateDefense(id, city) then return "defense" end
	if not DCS_EnsureIdentityText(id) then return "text" end
	if not DCS_EnsureCityStateAbilities(id) then return "abilities" end
	if not DCS_EnsureCityStateTurnTasks(id) then return "turn_tasks" end
	local minor = Players[id]
	if minor:GetInfluence():CanReceiveInfluence() ~= true then return "influence" end
	local a, b = Players[actor]:GetDiplomacy(), minor:GetDiplomacy()
	if not a:HasMet(id) then a:SetHasMet(id) end
	if not b:HasMet(actor) then b:SetHasMet(actor) end
	if a:HasMet(id) ~= true or b:HasMet(actor) ~= true then return "contact" end
	return "ok"
end

-- Validate the layout against a known live player before touching any slot.
-- An empty minor list is legitimate in a zero-city-state game.
local function layoutMatches(actor)
	local s = native.GetPlayerSnapshot(actor)
	return native.HasGamePlayer(actor) == 1 and s and s.read_status == 0
		and s.global_list_state == 5 and (s.city_state_list_state == 4 or s.city_state_list_state == 5)
		and s.global_target_pointer_hits == 2 and s.global_target_slot_hits == 3
		and s.target_slot_id_read == 1 and s.target_slot_id == actor
		and s.target_initialized_read == 1 and s.target_initialized == 1
		and s.target_alive_read == 1 and s.target_alive == 1
end

local function identity(civ)
	local row = GameInfo.Civilizations[civ]
	if not row or row.StartingCivilizationLevelType ~= level then return nil,nil,"civilization" end
	local leader
	for rel in GameInfo.CivilizationLeaders() do
		if rel.CivilizationType == civ then
			if leader and leader ~= rel.LeaderType then return nil,nil,"ambiguous_leader" end
			leader = rel.LeaderType
		end
	end
	if not leader or not GameInfo.Leaders[leader] then return nil,nil,"leader" end
	return row, leader
end

-- A display failure must never prompt the caller to repeat a completed founding.
local function display(id,civ,leader,color)
	local sync = ExposedMembers and ExposedMembers.DynamicCityStateSync
	if not sync then return end
	local ok, result = pcall(sync,id,civ,leader,color)
	if not ok or not result then print("DynamicCityState: frontend sync failed",id,result) end
end

local function run(tx, actor, civ, x, y)
	if not native then return "backend" end
	for _, name in ipairs({"GetNativeSlotStatus","HasGamePlayer","PrepareClosedCityState",
		"ActivatePlayer","GetPlayerSnapshot","ColorTypeIndex","SetPlayerColorBySlot",
		"GetPlayerColorBySlot","CreateCityNative","SetCityStateIdentityText",
		"PublishCityStateReady","InitializeCityStateTurnTasks"}) do
		if type(native[name]) ~= "function" then return "backend" end
	end
	if GameConfiguration.IsNetworkMultiplayer() ~= false then return "network" end
	if GameConfiguration.GetValue("RULESET") ~= "RULESET_EXPANSION_2" then return "ruleset" end
	local w, h = Map.GetGridSize()
	if not valid(actor,62) or not valid(x,w) or not valid(y,h) or type(civ) ~= "string" then
		return "arguments"
	end
	local major = Players[actor]
	if not major or major:IsAlive() ~= true or
		PlayerConfigurations[actor]:GetCivilizationLevelTypeName() ~= "CIVILIZATION_LEVEL_FULL_CIV" then
		return "actor"
	end
	if not free(major,x,y) then return "location" end
	if not layoutMatches(actor) then return "layout" end
	local row, leader, problem = identity(civ)
	if problem then return problem end
	if not row.Name or not row.Description or not row.Adjective or not GameEffects
		or not GameEffects.GetModifiers or not GameInfo.Units["UNIT_WARRIOR"] then return "rules" end
	local color = native.ColorTypeIndex(civ)
	if type(color) ~= "number" or color == 0 or color == -1 or color == 4294967295 then
		return "color_type"
	end
	local id, closed = selectSlot(civ, leader)
	if not id then return "capacity" end
	-- Keep a persistent claim even on a partial native failure. Never re-activate it.
	local key = prefix .. id
	Game:SetProperty(key, "pending")
	if Game:GetProperty(key) ~= "pending" then return "claim" end
	tx.slot = id
	if closed and native.PrepareClosedCityState(id,civ,leader) ~= 1 then return "prepare" end
	local cfg = PlayerConfigurations[id]
	if cfg:GetCivilizationTypeName() ~= civ or cfg:GetLeaderTypeName() ~= leader
		or cfg:GetCivilizationLevelTypeName() ~= level or native.GetNativeSlotStatus(id) ~= 5
		or native.HasGamePlayer(id) then return "identity" end
	local activated, result = pcall(native.ActivatePlayer,id,x,y)
	if not activated or result ~= 1 then
		-- A late native failure may already have exposed this player to the renderer.
		if native.HasGamePlayer(id) == 1 then pcall(native.SetPlayerColorBySlot,id,color) end
		return "activate"
	end
	if native.SetPlayerColorBySlot(id,color) ~= color or native.GetPlayerColorBySlot(id) ~= color then
		return "color"
	end
	local player = Players[id]
	if native.HasGamePlayer(id) ~= 1 or not registered(id) or not player or player:IsAlive() ~= true
		or player:GetCities():GetCount() ~= 0 then return "registration" end
	if not free(major,x,y) then return "location_changed" end
	local called, created = pcall(native.CreateCityNative,id,x,y,"")
	local city = Cities.GetCityInPlot(x,y)
	tx.created = city ~= nil and city:GetOwner() == id
	if not called or created ~= 1 or not tx.created or player:GetCities():GetCount() ~= 1 then
		return "create"
	end
	local code = ready(id,city,actor)
	if code == "ok" then
		Game:SetProperty(key, {civ=civ,x=x,y=y})
		display(id,civ,leader,color)
	end
	return code
end

-- Call once from Gameplay. No unit consumption or bonus envoy policy.
function DynamicCityStateFound(actor, civ, x, y)
	if busy then return false, "busy", nil, false end
	busy = true
	local tx = {created=false}
	local ok, reason = pcall(run,tx,actor,civ,x,y)
	busy = false
	if not ok then
		print("DynamicCityState: " .. tostring(reason))
		reason = "exception"
	end
	return reason == "ok", reason, tx.slot, tx.created
end

-- Restore only confirmed cities still owned by the same player. Never recreate
-- cities or replay first contact, and never overwrite a player's city name.
local function restore(id)
	local record = Game:GetProperty(prefix .. id)
	if type(record) ~= "table" then return end
	local city = Cities.GetCityInPlot(record.x,record.y)
	local cfg = PlayerConfigurations[id]
	if not city or city:GetOwner() ~= id or not Players[id]:IsAlive() or not cfg
		or not registered(id) then return end
	local row, leader = identity(record.civ)
	if not row then return end
	local current, who = cfg:GetCivilizationTypeName(), cfg:GetLeaderTypeName()
	local kind = cfg:GetCivilizationLevelTypeName()
	if (current and current ~= record.civ) or (who and who ~= leader)
		or (kind and kind ~= level) then return end
	if not current or not who or not kind or native.GetNativeSlotStatus(id) ~= 1 then
		if native.RestoreCityStateConfig(id,record.civ,leader) ~= 1
			or cfg:GetCivilizationTypeName() ~= record.civ or cfg:GetLeaderTypeName() ~= leader
			or cfg:GetCivilizationLevelTypeName() ~= level or native.GetNativeSlotStatus(id) ~= 1 then
			print("DynamicCityState: configuration restore failed",id)
			return
		end
	end
	local color = native.ColorTypeIndex(record.civ)
	if type(color) ~= "number" or color == -1 or color == 0 or color == 4294967295 then return end
	if native.GetPlayerColorBySlot(id) ~= color then
		native.SetPlayerColorBySlot(id,color)
	end
	if not (native.GetPlayerColorBySlot(id) == color and Players[id]:GetInfluence():CanReceiveInfluence()
		and DCS_EnsureIdentityText(id) and DCS_EnsureCityStateDefense(id,city)
		and DCS_EnsureCityStateAbilities(id) and DCS_EnsureCityStateTurnTasks(id)) then
		print("DynamicCityState: restore incomplete", id)
	else
		display(id,record.civ,leader,color)
	end
end

if native then
	Events.LoadScreenClose.Add(function()
		if GameConfiguration.IsNetworkMultiplayer() ~= false then return end
		for id = 0, 61 do
			local ok, err = pcall(restore,id)
			if not ok then print("DynamicCityState: restore failed",id,err) end
		end
	end)
end
