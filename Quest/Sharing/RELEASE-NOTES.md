# AC:Unreal / AC:VR v187

Windows, PC VR, Linux, Android and Quest share version **2026.12.21.187**.

## UCM 0.7.4 and death recovery

Update the client, then choose **Plugin Manager → Update all** at login. UCM is a separate download.

- **Stop on death** is in **Overview → Configuration** and UCM Micro. Leave it checked to stop the macro when you die. Clear it to keep the current run active through resurrection. The choice is saved with the active Character profile.
- With recovery enabled, UCM shows **Waiting for resurrection** and can evaluate death rules, change meta state and prepare a route. It keeps variables and the meta call stack, clears interrupted movement, casts and loot attempts, and waits for health to return and portal space to clear before acting again. You still need a route or meta that can get you back from the lifestone.
- Ordinary profiles stop by default. Existing imported metas without a saved preference retain their previous behavior. Imported vTank settings and commands support `StopMacroOnDeath`. Manual Stop, logout, a character change or a script error still ends the run. One-off jobs stay stopped.
- Lua automation plugins using API 1 or 2 can declare `"stop_on_death": false` in `plugin.json`. A saved profile choice takes precedence. During recovery the same script receives `s.dead` and can update local state and status. The host discards gameplay actions while dead. No helper plugin or keyboard restart is needed.

## Windows Decal and DCS

- DCS 2.0.0.3 can load through the managed Decal host. Added support for the network message, EchoFilter2 and SpellFilter interfaces used to read armor palettes, item spells and character spell knowledge. Plugins can read message fields independently and unsubscribe from events.
- In a comparison with retail, all eight color entries on five pieces matched. Four valid palette IDs appeared as **Unknown** on both clients because DCS has no names for them. The same cloak cleared the list on both clients.
- The six items had identical wield fields and 35 matching spell IDs in the two inventory exports. The original DLL labels character level as **Wield Missile** in its text output. Retail DCS hit a null reference formatting the enchanted items, so the completed lines could not be compared directly. The bridge preserves the original item data.
- Background identification requests from multiple plugins can finish without opening an unwanted examination panel. Explicit examinations still work. Pending requests clear when leaving the world.

## Player positions and loading

- Fixed a case where a stationary player could appear suspended while casting. The client now resolves the initial placement before applying queued movement and retries placement as the destination cell and collision become available.
- Remote players follow retail contact, position and teleport ordering. Repeated airborne samples from the same teleport no longer lift a resident player or send them to an unrelated cell. Independent velocity updates still apply. Gravity continues from rest, and touching a ceiling no longer counts as landing.
- Corrected DAT cache identity for short and long spellings of the same Windows path. Concurrent clients and streaming jobs can publish terrain, scenery and room tiles without exposing partially written files. Plugin saves also use safer replacement on long Windows paths.

## Lighting, rendering and performance

- In Enhanced mode, supported torches, lamps and colored sconces use their scene light in place of a flat glow card when dynamic lighting is active. Flame animation, spell effects, Classic appearance, uniform dungeon lighting and light budgets are preserved.
- Reduced repeated work on character poses, equipment, turns and keyframe conversion. Compatible rigid mesh sections share depth and shadow work. World objects skip unused depth calculations while rooms keep their depth priority.
- Reduced repeated room visibility checks, portal clipping allocations and redundant doorway geometry. Reused particle materials and prepared them earlier in the editor game preview.
- Reduced per-frame key binding lookups, pointer hit tests, Slate layout and clipping work. HUD and network updates reuse inventory lookups, avoid redundant preview and icon work, and refresh container contents without repeatedly raising the window. Fixed panel refresh on reveal and delayed login UI attachment when the viewport is unavailable.
- Reduced garbage collection overhead in Windows Development builds by keeping extra diagnostic scans for full purges. Windows game previews also avoid an unused Python collection hook by default and adjust reference scanning. Normal collection and teardown remain in place.
- Added optional diagnostics for individual Decal hosts, network callbacks, UI work, garbage collection and frame times during a hunt. Performance varies with the scene, plugin load and other programs running.

## Checks

- Added regression coverage for resurrection and meta transitions, repeated background appraisals, the reported floating caster, delayed collision, cache contention, animation lifetime, material depth, lighting and panel updates. Improved isolation of rendering, VR, plugin, storage and world-entry tests.
- Checked the original Decal plugin views, vTank, MiniRemote, Mag-Tools filters and the supported SDK interfaces. Packaging and automated checks do not establish physical phone, headset or native Linux GPU performance.
