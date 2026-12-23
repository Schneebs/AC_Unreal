# AC:Unreal / AC:VR v188

Windows, PC VR, Linux, Android and Quest share version **2026.12.23.188**.

After updating the client, choose **Plugin Manager → Update all** at login for **UCM 0.7.5**. UCM is a separate download.

## UCM startup, combat and loot

- UCM identifies mana stones and charges in the background. It can begin fighting, buffing or following a route without inspecting every stone first. The selected enemy gets priority for identification.
- Vital recovery skips a second scan of mana charges on shared consumable lists. Equipment recharge uses known supplies and checks the donor. The background checks follow your item mana, fill stones and idle recharge settings.
- Loot transfers and stack changes update the affected inventory rows. UCM reuses unchanged items when backpack slots shift. It checks parent packs, equipped items, trade status and corpse contents when deciding what is available.
- Wield and activation checks track the character properties each item actually needs. Changes to unrelated counters such as experience no longer force a full inventory rebuild.
- Lua reuses unchanged inventory data and loot rules across repeated appraisals. Matching notifications refresh when the selection, profile, rules, session or character changes.
- UCM saves log snapshots in the background. Equipment and companion saves keep the last good file and retry on a later tick if another program has the file open.

## Long hunts and graphics

- Reduced duplicate texture data and repeated decoding work. Outfits, dyes, fades and different texture sampling modes share compatible resources. Visible actors keep their materials when older cache entries are released.
- Texture and terrain caches shrink under memory pressure and wait for sustained recovery before expanding. Hidden-world mode also retains fewer terrain blends. This helps limit paging during long hunts or when running several clients.
- Corpses can reuse creature geometry. The client skips building unnecessary distant mesh variants and avoids rebuilding shared parts for held gear.
- Fixed the straight-edged red patch where ground glows intersected terrain. Five glow colors now fade at the surface where scene depth is available. This applies to individual and batched effects. Upright volcanic wisps, weather and other spell effects keep their original rendering.
- Expanded optional hunt diagnostics for frame stalls, Lua and inventory work, memory pressure and texture use. Performance varies with the scene, other programs and available memory.

## Logging and cleanup

- Packaged clients start with routine disk logging off. UCM keeps new warnings and errors in memory by default and honors existing preferences. Enable **Save UCM log** in UCM Log or launch the client with `-log` for diagnostics. The Windows VR launcher checks headset startup without creating a log for every launch.
- AC:Unreal asks before deleting inactive client, VR, UCM and installer logs that are at least 48 hours old. The prompt shows how many files qualify and the space they use. Recently modified files, chat transcripts, settings and profiles are excluded.
- **Yes** cleans those files once. **No** postpones the prompt for two days, even across restarts. **Don't show this again** remembers either answer. Use **UCM Log → Review old logs** to check manually or **Reset cleanup choice** to restore the prompt.

## Windows Decal

- Added support for the Json.NET 13 dependency included with ThwargFilter 7.5. Older releases using Json.NET 7 remain supported. The host checks the matching library in the filter folder.

## ACE server source

The fork also includes upstream ACEmulator changes through `e640ecd1e`. These cover packet handling and retransmission, movement and physics, landblock residency, object and treasure generation, DAT readers and writers, shared networking and physics projects, .NET 10, Serilog, dependency updates and build and test tooling. Server changes take effect when a server operator updates their server.

## Verification

Offscreen checks covered the ground-glow edge, UCM startup, cache limits and log cleanup choices. Windows Decal checks included 13 plugin views, 121 Mag-Tools filter cases and 182 message cases. This release has not been tested on a physical phone, Quest, PC VR headset or native Linux GPU.
