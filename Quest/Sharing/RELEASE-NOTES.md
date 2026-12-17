# AC:Unreal / AC:VR v185

Windows, PC VR, Linux, Quest and Android share version **2026.12.16.185**.

## UCM 0.7.2 and Follow Corners

- On the login screen, open **Plugin Manager → Update all** to get UCM. The plugin updates separately from the client.
- Follow retries after a five-second stall and stays on through long fights, looting and blocked doors. Keeping a route loaded while following no longer builds up a second combat detour.
- If the leader disappears, you finish the trail to their last known position, wait there and resume when they return. Catching up in clear view clears old turns. A leader across a wall won’t pull you through it.
- Crowded rooms keep the leader in the player list. Changing leaders, stopping follow or teleporting clears the old trail.
- Normal routes reset the obstruction count after 0.6 m of progress toward the waypoint. Three consecutive stalls still pause a blocked route.
- UCM applies minimum range, acquisition range and ignore rules even with only one nearby target reported. Leaving range ends the attack so navigation can resume.

## Windows Decal and vTank

- vTank gets door state, kill ownership and item details in the order it needs to open gates and check corpses. Late replies no longer toggle a newly opened corpse closed or revive loot that already merged into a stack.
- Improved **VT MiniRemote** checkmarks on different VVS skins and resync after failed actions or reconnects. **Virindi Reporter** can send fellowship and allegiance reports.
- Plugins can open the salvage panel with an owned Ust, add eligible items and submit the batch using the game’s normal checks.

## Live in Yaraq’s Red Rat Cave

- vTank used three gates, opened **20/20** rat corpses and picked up four tails with Gardener LootSnobV4.
- In a separate two-client hunt, the UCM follower completed **11/11** corpses, collected both tail types and resumed on its own after the leader disappeared for about 17 seconds.

## Movement, combat and loot

- Improved approach, retreat, charge speed, steering and final facing. Losing a target or reaching a dying opponent releases movement. Auto-attack errors stop repeat attacks without canceling a newer manual attack.
- Combat checks the selected creature when you click an attached part. Radar respects visibility flags and the same ranges in desktop and VR. Target cycling accounts for elevation, allies and fellowship order.
- Bind **Use next unopened corpse** to cycle through bodies. Closing a container clears stale contents and selections while keeping your pickups. Loot, trade, vendor, book and housing windows respect reach and elevation.
- UCM and Item Tools use the same position for routes, looting and buffs. Chat links can trigger plugin actions or start a tell.

## Windows plugin compatibility

- Improved startup and cleanup for managed services, filters and plugins, callback order, item identification, inventory and equipment updates, character options, spell bars, spell components, XP requests, status, trade and vendor events.
- Fixed classic control bindings, dropdown refresh and HUD dragging. VVS honors layering, pinning, minimize and opacity settings. Labels and icons follow their objects.

## Performance and platforms

- **Alt+H** releases distant terrain after two seconds outdoors, keeps nearby collision and preserves your HUD settings. Switching apps pauses background drawing and panel refresh while UCM and Decal keep running. Lower FPS caps still apply.
- In one local hidden-world comparison, draws fell from **190 to 2**, with **322 MiB less working memory** and **192 MiB less VRAM** used.
- Moved Windows, PC VR, Linux, Android and Quest to **Unreal Engine 5.9**. Updated materials, mesh support and Android build tools.

## Compatibility checks

- Tested 121 Mag-Tools chat and status cases through 29 original filter controls. The local Windows checks included the original Virindi HUDs, vTank, Item Tool, GoArrow, TreeStats, AC+, TargetHUD, ChaosHelper, Global Inventory, Integrator2, Window Tool, Mag-Filter and ThwargFilter.
- New tests cover plugin callbacks, target selection, route recovery, inventory, UI behavior and the Quest keyboard.

## More details for players and plugin authors

- Follow Corners keeps the next turns first when its 512 samples fill up. A close pass clears a stale loop only in clear view and within both the configured follow distance and 2.4 m. Once the leader is outside client awareness, UCM cannot record unseen steps.
- Movement uses the server's point or cylinder distance, minimum retreat distance and final turn. Radar checks 25 m indoors and 75 m outdoors. A distant selection can remain while visible. The closest and next unopened corpse actions use confirmed opens.
- Trade closes beyond 5 m and housing beyond 9 m. Loot, vendor and book windows use the object's reach. Carried books stay accessible.
- Managed Decal plugins receive updated identification, status, skill, spellbook, cast, vital, death, movement and chat events. Services can resolve their own directories and exchange adapter messages. Classic views support more keyboard, mouse, focus and dropdown events. Updated VVS glyph colors and outlines improve contrast on light and dark skins.
- This update covers managed Windows plugins. Plugins requiring the original game's process memory, Direct3D 9 device or a native COM plugin site still need the retail client.
- Hidden mode respects lower frame limits up to 20 FPS. Distant terrain returns when you restore the view. Memory and drawing measurements are from one local comparison and will vary by system.
- The UE 5.9 migration includes updated procedural meshes, world baking, materials and Android SDK and JDK discovery. The official plugin publisher now accepts the same 512 KiB Lua entry point limit as the client.
