-- Isolated Lua 5.1 fixture. Run from this recipe directory.
local function const(v) return function() return v end end
local function rows(t)
	return function()
		local i = 0
		return function() i = i + 1; return t[i] end
	end
end
local props, cities, tasks, mods, colors = {}, {}, {}, {}, {}
local mode, loads, activated, creates, publishes, assemblies = "", nil, 0, 0, 0, 0
local minor = "CIVILIZATION_LEVEL_CITY_STATE"
local civ = "CIVILIZATION_AKKAD"
Game = {GetProperty=function(_,k) return props[k] end, SetProperty=function(_,k,v) props[k]=v end}
GameConfiguration = {GetValue=const("RULESET_EXPANSION_2"), IsNetworkMultiplayer=function() return mode=="network" end}
Events = {LoadScreenClose={Add=function(f) loads=f end}}
Map = {GetGridSize=function() return 100,100 end,
	GetPlot=const({GetOwner=const(-1), GetUnitCount=function() return mode=="occupied" and 1 or 0 end})}
Cities = {GetCityInPlot=function(x,y) return cities[x] end}
GameInfo = {
	Civilizations={[civ]={Name="n",Description="d",Adjective="a",StartingCivilizationLevelType=minor}},
	Leaders={L={}}, CivilizationLeaders=rows({{CivilizationType=civ,LeaderType="L"}}),
	Units={UNIT_WARRIOR={Combat=20}}, LeaderTraits=rows({{LeaderType="L",TraitType="T"}}),
	CivilizationTraits=rows({}), TraitModifiers=rows({{TraitType="T",ModifierId="M"}})
}
GameEffects = {GetModifiers=function() return mods end, GetModifierOwner=function(i) return i end,
	GetObjectType=const("LOC_MODIFIER_OBJECT_PLAYER"), GetObjectsPlayerId=function(i) return i end,
	GetModifierDefinition=const({Id="M"})}
local function player(id)
	local met = {}
	return {IsAlive=const(true), GetInfluence=const({CanReceiveInfluence=const(true)}),
		GetDiplomacy=const({HasMet=function(_,other) return met[other]==true end,
			SetHasMet=function(_,other) if mode~="contact" or id==0 then met[other]=true end end}),
		GetStats=const({UpdateMaxMeleeStrengthTrained=function(_,n) assert(n==20) end}),
		GetCities=const({GetCount=function() return cities[id] and 1 or 0 end,IsValidFoundLocation=const(true)})}
end
Players = {[0]=player(0)}
PlayerConfigurations = {[0]={GetCivilizationTypeName=const("MAJOR"),GetCivilizationLevelTypeName=const("CIVILIZATION_LEVEL_FULL_CIV")}}
local function addSlot(id)
	PlayerConfigurations[id]={GetCivilizationTypeName=const(nil),GetLeaderTypeName=const(nil),
		GetCivilizationLevelTypeName=const(nil),status=2}
end
local n = {}
DynamicCityStateNative = n
function n.GetNativeSlotStatus(id) return PlayerConfigurations[id].status end
function n.HasGamePlayer(id) if Players[id] then return 1 end end
function n.PrepareClosedCityState(id,c,l)
	local cfg=PlayerConfigurations[id]
	assert(cfg.status==2 and c==civ and l=="L")
	cfg.GetCivilizationTypeName=const(c)
	cfg.GetLeaderTypeName=const(l)
	cfg.GetCivilizationLevelTypeName=const(minor)
	cfg.status=5
	return 1
end
function n.ActivatePlayer(id,x,y)
	activated=activated+1
	assert(x==id and y==4 and n.GetNativeSlotStatus(id)==5 and not Players[id])
	if mode=="activate" then return nil end
	PlayerConfigurations[id].status=1
	Players[id]=player(id)
	return 1
end
function n.GetPlayerSnapshot(id)
	return {read_status=0,global_read_status=0,city_state_read_status=0,
		global_bad_member_pointer_count=0,global_bad_member_id_count=0,
		city_state_bad_member_pointer_count=0,city_state_bad_member_id_count=0,
		global_target_pointer_hits=2,global_target_slot_hits=3,
		city_state_target_pointer_hits=2,city_state_target_slot_hits=3,
		global_list_state=mode=="layout" and 0 or 5,
		city_state_list_state=id==0 and 4 or mode=="registration" and 0 or 5,
		target_slot=id,target_slot_valid=1,target_pointer_found=1,target_slot_id_read=1,
		target_slot_id=id,target_initialized_read=1,target_initialized=1,target_alive_read=1,
		target_alive=1,target_turn_tasks_read=cities[id] and 1 or 0,owner_matches=cities[id] and 1 or 0,
		target_turn_tasks_a_size=tasks[id] and 15 or 0,target_turn_tasks_a_capacity=16,
		target_turn_tasks_b_size=tasks[id] and 6 or 0,target_turn_tasks_b_capacity=8,
		target_turn_tasks_c_size=tasks[id] and 3 or 0,target_turn_tasks_c_capacity=4}
end
n.ColorTypeIndex=const(10)
function n.SetPlayerColorBySlot(id,c) colors[id]=c; return c end
function n.GetPlayerColorBySlot(id) return colors[id] end
function n.CreateCityNative(id,x,y,name)
	creates=creates+1
	assert(colors[id]==10 and x==id and y==4 and name=="")
	if mode=="silent" then return 1 end
	local center={GetDefenseStrength=function() return mode=="defense" and -3 or 10 end}
	cities[x]={GetOwner=const(id), GetX=const(x),GetY=const(y),
		GetDistricts=const({GetDistrictAtLocation=const(center)})}
	if mode=="throw" then error("native failure") end
	return 1
end
function n.SetCityStateIdentityText(id,short,long)
	local cfg=PlayerConfigurations[id]
	cfg.GetCivilizationShortDescription=const(short)
	cfg.GetCivilizationDescription=const(long)
	return 1
end
function n.PublishCityStateReady(id)
	publishes=publishes+1
	if mode~="abilities" then mods[id]=id end
end
function n.InitializeCityStateTurnTasks(id)
	assemblies=assemblies+1
	if mode~="turn_tasks" then tasks[id]=true end
end
dofile("DynamicCityState.lua")
local function check(test,x,code,slot,city)
	mode=test
	local ok,reason,id,created=DynamicCityStateFound(0,civ,x,4)
	assert(ok==(code=="ok") and reason==code and id==slot and created==city,test.." got "..reason)
end
local original = n.CreateCityNative
n.CreateCityNative = nil
check("",1,"backend",nil,false)
n.CreateCityNative = original
check("network",1,"network",nil,false)
check("occupied",1,"location",nil,false)
check("",1,"capacity",nil,false)
assert(activated==0)
addSlot(1)
check("layout",1,"layout",nil,false)
assert(activated==0 and next(props)==nil)
check("",1,"ok",1,true)
check("",1,"location",nil,false)
addSlot(2)
n.PrepareClosedCityState(2,civ,"L")
local displays=0
ExposedMembers={DynamicCityStateSync=function(id,c,l,color)
	assert(c==civ and l=="L" and color==10 and (id==1 or id==2))
	displays=displays+1
	return true
end}
check("",2,"ok",2,true)
assert(displays==1)
local repairs=0
function n.RestoreCityStateConfig(id,c,l)
	repairs=repairs+1
	assert(id==1 and Players[id] and c==civ and l=="L")
	n.PrepareClosedCityState(id,c,l)
	PlayerConfigurations[id].status=1
	return 1
end
loads()
assert(repairs==0)
addSlot(1)
PlayerConfigurations[2].GetCivilizationTypeName=const("OTHER")
mode="layout"
loads()
assert(repairs==0)
mode=""
loads()
loads()
assert(displays==5) -- one founding, two initial restores, two valid repeats
assert(repairs==1 and PlayerConfigurations[1]:GetCivilizationTypeName()==civ)
assert(PlayerConfigurations[2]:GetCivilizationTypeName()=="OTHER")
assert(activated==2 and creates==2 and publishes==2 and assemblies==2)
addSlot(3)
check("activate",3,"activate",3,false)
check("",3,"capacity",nil,false)
addSlot(4)
check("registration",4,"registration",4,false)
assert(creates==2)
addSlot(5)
check("silent",5,"create",5,false)
addSlot(6)
check("throw",6,"create",6,true)
for i,code in ipairs({"defense","abilities","turn_tasks","contact"}) do
	addSlot(i+6)
	check(code,i+6,code,i+6,true)
end
print("Dynamic founding fixture passed")
