-- 游戏设置界面（高级选项）里的开关。插件只能在对局里读到它们，所以由
-- Script/GameSetupBridge.lua 在进入对局 / 读档时把值传给插件。
-- 插件或对应模块没加载时，这些选项照样显示，只是不起作用。

--------------------------------------------------------------------------
-- PolicyObsolescenceTiming：回合中途完成市政时立即移除被淘汰的政策卡（默认关）。
-- 关闭时这些卡留到下一次回合激活、城市和单位结算之后才移除。
--------------------------------------------------------------------------
INSERT INTO Parameters
	(ConfigurationGroup, ConfigurationId, DefaultValue, Name, Description, Domain, GroupId, Hash, ParameterId, SortIndex)
VALUES
	('Game', 'POLICY_OBSOLESCENCE_TIMING_IMMEDIATE', 0,
	 'LOC_POLICY_OBSOLESCENCE_TIMING_IMMEDIATE_NAME', 'LOC_POLICY_OBSOLESCENCE_TIMING_IMMEDIATE_DESCRIPTION',
	 'bool', 'AdvancedOptions', 0, 'PolicyObsolescenceTimingImmediate', 2002);

INSERT INTO ParameterDependencies
	(ConfigurationGroup, ConfigurationId, ConfigurationValue, Operator, ParameterId)
VALUES
	('Game', 'WORLD_BUILDER', '1', 'NotEquals', 'PolicyObsolescenceTimingImmediate');
