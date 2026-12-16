-- GameSetupBridge.lua —— 把游戏设置里的开关（Data/GameSetup.sql）传给插件。
-- gameplay 脚本：每次进入对局、每次读档都运行一次。
-- 插件或对应模块没加载时，对应的 Lua 全局表不存在，这里只打印一行，不报错。
-- Lua.log 里以"模块名|"开头的行供测试核对。

--------------------------------------------------------------------------
-- PolicyObsolescenceTiming：回合中途完成市政时立即移除被淘汰的政策卡（默认关）。
-- 插件的默认行为（回合开始时过期的卡延后到城市和单位结算之后才移除）不需要这个脚本。
--------------------------------------------------------------------------
local function PolicyObsolescenceTiming_Apply()
	local value = GameConfiguration.GetValue("POLICY_OBSOLESCENCE_TIMING_IMMEDIATE")
	local on = (value == true or value == 1)
	local api = PolicyObsolescenceTiming
	if api ~= nil and api.SetImmediate ~= nil then
		local available = api.SetImmediate(on)
		print("PolicyObsolescenceTiming|plugin=present|immediate=" .. tostring(on and available)
			.. "|available=" .. tostring(available))
	else
		print("PolicyObsolescenceTiming|plugin=missing|immediate_requested=" .. tostring(on))
	end
end

PolicyObsolescenceTiming_Apply()
