# GhostFix · Player connection correction (GameCore)

> [中文](README.md) | English

Build and test this plugin with its [Global companion](../../Global/GhostFix/README.en.md). Both projects share the [protocol and image checks](../../Global/GhostFix/common/).

The [entry point](dll/ghostfix_core_plugin.cpp) checks the ABI and XP2 image, uses Loader HookName to resolve `GameCore::Messages::PlayerConnectionChange::Execute`, verifies the prefix and field accesses for the player ID and kick flag and registers the callback through Loader InstallHook.

The callback clears `m_bkicked` only when Global confirms a current kick mark with the matching epoch, request and player. It forwards the message to the original handler. Missing, stale or negative replies leave the flag unchanged. The debug log line `PCC m_bkicked -> 0` records a correction, not plugin startup.

On unload, Core disables player queries and sends End to Global. Loader owns cleanup of the PCC hook. Test marked and unmarked players, repeated matches, stale replies and a missing Global plugin.
