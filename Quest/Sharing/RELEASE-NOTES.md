# AC:Unreal / AC:VR v186

Windows, PC VR, Linux, Android and Quest share version **2026.12.19.186**.

## UCM 0.7.3

Update the client, then choose **Plugin Manager → Update all** on the login screen. UCM updates separately from the client.

- **Follow leader through portals** is a new checkbox under Route behavior. In Micro, look for **Follow portals**. It starts off, saves with the route and works with or without Follow around corners.
- The follower watches for the leader to teleport and uses the portal at the departure point. This also covers a destination update arriving before the leader disappears. If portals overlap, UCM needs to see which one the leader targeted. Losing sight of someone alone won't trigger portal use. Your character still has to meet the portal requirements.
- UCM checks eligible rare corpses first, then prefers the nearest. It respects ownership, fellowship sharing, reservations, distance and visibility. Waiting on one corpse's identification no longer holds up another ready corpse.

## Windows Decal plugins

- **Oracle of Dereth 2.5.0** can open from the plugin bar. With vTank running in the same client, use `/od vtank` to see macro, combat, loot, navigation and meta settings and the active profile names. Oracle can read fellowship and landcell data. It recognizes when vTank stops or reconnects.
- Managed plugins can load declared DLL dependencies from their folder or the Decal catalog, including nested libraries and registrations where the filename differs from the assembly name. The host checks assembly identity and includes dependencies in its saved fingerprint. Loading a library does not start a second plugin.
- Any managed consumer can request the supported vTank and Item Tool services. The bridge shares only the requested services and refreshes subscriptions after login or a provider restart. Classic Looter queries reach the active vTank instance. Plugin command families can register without claiming normal game or chat commands.
- Fixed fellowship roster, leader, open status and XP-sharing data. Plugins receive scaled object heights, item property changes, removals and updated mana values. Virindi HUDs release stale controls and input when switching characters.
- Native COM plugins, arbitrary calls between processes and features that depend on retail memory or graphics pointers still have limits. This includes some Oracle screenshot and visibility controls.

## Housing and character options

- House entry now checks the full character collision radius at outdoor boundaries and restricted rooms. The client tracks access changes for owners, guests, allegiance members and the public. A guest can enter without storage permission.
- A rejected crossing plays the house effect on the visitor, scaled by movement speed. **Disable house restriction effects** hides that effect only. Applying other character options preserves the server's mouse-turning preference.
- Character creation rotation arrows now start and stop continuous rotation with a click. The preview takes three seconds per turn and keeps its angle when you pick an eye color. Turn a ranged Olthoi slightly to see the eyes under the brow.

## Network, chat and interface

- Public and private skill, attribute and vital updates are ordered per character. Other characters' stats stay off your HUD. Decal receives the original packet data, including the owner ID.
- Open examinations refresh when inscriptions or authors change. A property update won't count as an unrelated identification reply, submit an unsaved draft or reopen the panel.
- Corrected ordinary emote delivery and duplicate local soul emotes. Portal storm warnings now distinguish crowding, imminent danger, forced teleport and all-clear. The indicator clears after two minutes without a new warning. Updated its help text and visual effects.
- Administrative plugin queries use the retail response format and report only a ready native provider. The fallback leaves local Decal and Lua installations private.
- Improved hover tooltip initialization and preserved explicit effects-lighting limits when graphics preferences refresh.

## Verification

- Added coverage for portal departure order, rare-corpse selection, guest permissions, house effects, character options and preview rotation. Automation now isolates plugin profiles and map settings, and distinguishes AC1 terrain and sky fixtures from imported Legions artwork.
- Compared 182 message cases across 47 installed Decal schemas and tested 31 additional update and removal layouts. Checked Oracle, vTank, Item Tool, MiniRemote, Mag-Tools, GoArrow and other original DLLs in local fixtures.
- A private ACE server test verified administrative replies and house rejection with effects on, off and on again. Packaging and automated checks do not establish physical headset or phone compatibility.
