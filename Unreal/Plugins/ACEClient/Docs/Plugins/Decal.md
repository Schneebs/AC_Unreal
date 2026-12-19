# Optional Decal compatibility

Open **Plugin Manager → Installed → Decal plugins** at login, or
**Plugin Manager → Decal plugins** in the desktop game. Opening the page
does not start anything. You can leave your Lua plugins enabled.

## Virindi Tank

Enable UCM and open **UCM → Import**. Select the file type, enter your vTank profile folder and choose **Refresh folder**. UCM can import
character settings (`.usd`), routes (`.nav`), loot rules (`.utl`) or metas
(`.met`). Keep files referenced by a meta together. Check UCM's import reports
for unsupported settings. UCM saves its own profiles and keeps the originals.

In **UCM → Import**, enable **Handle /vt locally with UCM** to use UCM's supported command set
with the old prefix. Try `/vt help`, `/vt nav load Walking`, `/vt start` and
`/vt stop`. Loading a route does not start a hunt. The command option is
independent of the selected import folder.

## GoArrow

Enable Waypoint and open **Waypoint settings**. Browse for your `locations.xml`. **Import locations** replaces Waypoint's saved atlas after
validation. It leaves the source XML alone. See [Waypoint](Waypoint.md) for
portal routing and how to select another file.

Enable **Handle /goarrow locally with Waypoint**. Try `/goarrow to 42.0N, 33.6E`,
`/goarrow find Holtburg`, `/goarrow to Holtburg`, `/goarrow dest`,
`/goarrow on`, `/goarrow off`, `/goarrow map` or `/goarrow clear`.
Search lists up to five matches. An ambiguous destination keeps the existing arrow.
Location and destination output stays local.

Each prefix is optional. A running original DLL gets its prefix first.
Otherwise, enabled shortcuts go to UCM or Waypoint. If neither handles a
prefix, normal chat and server command handling applies.

## Run the original plugins on Windows

1. Open **Plugin Manager → Decal plugins** and check the plugin you want to run. AC:Unreal looks up registered DLLs and checks the standard vTank and GoArrow install folders. If it needs a DLL’s location, checking the plugin opens a file picker.
2. Enabled plugins restore automatically on subsequent launches. Each helper runs with your Windows file and network access and receives character data and in-game chat. Load the game files before enabling vTank. Keep GoArrow’s map archives in its original `Huds` directory.
3. Click a plugin’s icon on the in-game bar to show or hide its view. With the UI unlocked, right-click a resizable VVS title bar to restore its retail size.
4. Uncheck the plugin to stop its helper and clear its saved startup choice.

The Windows x86 helper binds managed references in memory. No installation
files or Windows Decal registrations are changed. Profiles live under
`%LOCALAPPDATA%\ACUnreal\Decal\uTank2` and
`%LOCALAPPDATA%\ACUnreal\Decal\GoArrow`. GoArrow copies available map
archives and location databases on first use. vTank copies missing macro, navigation, loot, meta and character settings from the folder beside its DLL. On first import, a conflicting macro, route, loot or meta profile is available under a **Retail** name. Open **Profiles** and clear **Mine only** to see shared macro profiles. Classic loot profiles require the installed Virindi Tank Classic Looter. vTank uses
the character's learned spells, trained magic skills and carried components
to choose buffs. On login, a returning character with an empty generated equipment
profile can recover the populated macro selected in retail. The private character
settings file is backed up with the suffix `.before-retail-import`, and the route,
loot and meta selections carry forward. Open its **Items** tab, select a wand in inventory and click
**Add** to register the wand in the active profile. When available, the helper
seeds a missing private GameInfoDB from the copy beside the installed DLL.
The supported vTank build starts with local game data. To request a database
update from Virindi, enter `/vt getdb` in chat.

### Experimental limits

VVS control panels and bitmap HUDs draw in the game viewport. Windows supplies the file picker for manually located DLLs.
The bridge supplies positions, inventory and nearby object changes, vitals,
skills, known spells, active enchantments, appraisal data, spell and
component tables, current indoor cell data and local chat. Each subscribed helper
can filter incoming chat before display. Plugin chat output carries the original
color and the SDK destination (default, main, or one of four side windows).

Commander Radar can request world markers. General COM plugins and other
external loot plugins still need additional services.
Using an owned Ust opens the game's salvage panel. Plugins can add items and submit the queue through the same ownership, material, and retained-item checks as the player.
Some icons are placeholders. Movement, item transfers,
outgoing chat and full combat automation remain incomplete. The tested
vTank build catches an internal error during shutdown after clearing its
controls. Offline tests cover profile recovery, macro start/stop, buff selection, nested inventory, monster positions and melee attack requests.
They do not establish unattended hunting or live-server compatibility.

### Mag-Tools and Mag-Filter (Windows)

Enable **Mag-Tools** in Plugin Manager to open its original view from the plugin bar.
Enable **Mag-Filter** separately to use `/mf`. Decal registers it as a network
filter; like retail, it has no toolbar panel. A saved start loads the filter
before character selection, even when Mag-Tools and Lua plugins are disabled.
Enable **Virindi Tank** for its loot-rule and inventory-profile features, and
**Virindi Item Tool** for automatic buying/selling. These features call the
running original plugins for the same character. Starting MagTools does not
launch another vTank instance. Plugins can be enabled in either order.

MagTools receives vTank's active loot decisions and Item Tool's busy/idle
notifications. Its separate `.utl` profiles run through the installed Classic
Looter without replacing vTank's active profile. Calls are rejected if the
provider stops, changes characters or belongs to another client. Source DLLs,
retail profiles and Decal registrations remain untouched.

Commands go to the enabled DLL's own parser. Mag-Tools receives the game window
of its standalone client for movement, key and mouse commands. Its named dialog,
chat size, fellowship and quit commands use Unreal's corresponding controls.
Open **Mag-Tools → Misc → Filters** and check the messages you want to hide. The
three Status Text options control the on-screen notice independently of any
chat window configured to show the same message. A slow or stopped helper
releases its pending decision. Other helpers' suppression decisions still apply.

Mag-Tools’ foreground/background FPS settings
limit the game itself. A lower game/engine cap still takes precedence.

Vendor buys resolve names against the open merchant's stock, including on older
Mag-Tools builds that searched the backpack. A same-named item in your pack
is never substituted for a vendor item. Sells continue to use inventory.

Mag-Filter supports default/next character by name or sorted index, immediate
and delayed login commands, and character-select FPS. Its login queues run
once when the new character has materialized. An ordinary portal doesn't
replay them. A reconnect to the same account retains them; changing accounts
or servers clears them. Escape at character select closes the standalone
window, after any in-game dialog is dismissed. A character the server reports
as still in world gets up to three retries; other errors return control to the player.

On first use, existing retail settings XML and Mag-Tools looter profiles in
`Documents/Decal Plugins` are copied into the plugin's private AC:Unreal
profile. Existing AC:Unreal files win. Editing them doesn't change retail.
Commands vary by DLL version: the installed build tested here predates
`/mt attack_melee` and `/mt send del` in the upstream source.

### Game data used by the original vTank DLL

The original spell selector computes range from the DAT base range, range per skill point, and the character’s magic skill. The bridge supplies both range fields, character option flags, effective allegiance rank, and chat focus. FileService includes material and creature names and the DAT skill definitions. Character and EchoFilter consumers also receive skill records, the spellbook, enchantments, and appraisal profiles. Appraisal Echo events include resource IDs and full-width integer qualities.

- Fellowship events report membership changes, fellow vitals and the outgoing panel subscription. A plugin enabled while already in a fellowship receives current membership, the subscription state and recently received vitals.
- `FileService.GetPortalFile` reads a requested resource from the player's active portal DAT. vTank uses the original palette bytes for color matching.
- `GetKeyboardMapping` exposes applied keyboard bindings, including changes during play. vTank can use the player's forward, backward, walk, turn and strafe bindings.
- The initial character description includes the current quality tables. Object creation carries the server's palette, texture and model substitutions.
  Login quality flags follow Decal's named resource/link contract. Their raw byte slices retain retail's wire flags.
- During play, EchoFilter receives ordered game messages from both directions. `RawData` preserves the original message bytes, including custom opcodes and extensions. Known structures expose named fields and their byte slices. A plugin starting mid-session receives reconstructed login and object records first.
- `RegionWindow` and `Region3D` report the client and world viewport rectangles in client pixels. Layout changes notify open plugins.

## Other registered plugins

Open **Plugin Manager → Decal plugins**. On Windows the client
reads the per-user and machine Decal plugin lists in both registry views.
It merges duplicate registrations by GUID. Each checkbox shows the plugin’s AC:Unreal activation state. The helper uses
the registered class when a DLL contains multiple entry points. It checks
the assembly and reports missing dependencies or APIs at startup.
Native COM registrations appear with their status. Check a missing managed DLL to locate its local copy.

The Windows helper starts one managed extension per process. It resolves
declared managed libraries next to the referring DLL or through the Decal
catalog, including registered files with a different filename. Each library
must match the referenced assembly name. Dependencies are included in the
saved fingerprint. Starting the parent does not activate another plugin.

Any managed consumer can subscribe to the supported vTank and Item Tool
interfaces. Start the provider in the same AC:Unreal client to see its live
state. Classic Looter operations use the active vTank helper. Loading a DLL
as a library gives access to its code and types. Calls to a separate running
instance still require a shared service. Native COM objects, retail memory
pointers and arbitrary managed object references cannot cross processes.

The native x86 COM build of Tings needs a COM plugin site. UtilityBelt and
UBLoader use the original client's Direct3D 9 device and UtilityBelt also
reads retail physics and SmartBox memory. The managed helper cannot supply
those resources. These DLLs remain unsupported.

Each running plugin publishes its own toolbar entries. The bar follows changes
to the plugin's view and HUD registrations and removes the entries when the
helper exits. A view without artwork uses a text label. Chat-only plugins can
operate without adding a button.

Opening a Virindi View Service window from the plugin bar applies its saved
retail skin. Each window can have its own override. Windows that inherit a
theme use the player's current VVS default. The Windows helper reads the local
VVS settings and looks for custom skins in the configured XML theme folder.
After changing a theme in retail VVS, close and reopen the window in AC:Unreal
to pick up the change. These lookups leave the player's VVS settings intact.

The following original Windows DLLs have offline toolbar and interaction coverage.

- **Oracle of Dereth 2.5.0** opens from its toolbar icon. Use `/od vtank`
  to check the macro, combat, loot, navigation, meta and profile names.
  The command reports vTank as unavailable when its provider stops. The
  fellowship and landcell readers use the current character's game data.
  Features that require raw retail panel or physics pointers, including
  some screenshot and visibility controls, have limited support.

- **Virindi Item Tool** opens its Give, Buy and Comps tabs. Check its entry in **Decal plugins**. Keep the retail vTank and VTClassic libraries installed. The Give tab takes
  the selected target and item, and Buy uses the open vendor's merchandise.
  Tools that require a live vTank instance across plugins, such as loot-profile
  classification, still require further integration.
- **SSSort** reads appraisal data and requests pack reordering. Start SSSort to use its pack controls.
- **Virindi Sense** adds a named object to its watch list. **Virindi Reporter**
  reads 64-bit character XP and reports the gain for the session.
- **Commander Radar** rescans nearby creatures and lists matches. Its toolbar
  uses the bitmap embedded in the DLL.
- **SkunkVision** controls slope highlighting, water highlighting and dungeon
  lighting through the game's terrain overlay. An active Lua terrain overlay
  takes priority.
- **Virindi Chat System 5** opens its original rule editor and saves filters in
  its SQLite database. Its original rules can suppress a matching line or change
  its color and destination window. Unmatched lines follow the game's chat routing.
- **Virindi Global Inventory** opens its original six-tab interface from the
  plugin bar. Its private per-server database tracks character attributes,
  skills, vitals, XP and inventory. Keep its matching `System.Data.SQLite.dll`
  installed beside the original plugin. Identification requests use Decal's
  fair queue with retry, expiry, cancellation and response completion.
- **Virindi Hotkey System** lists registered actions from other running hosts
  and stores edited keyboard shortcuts. Start the plugin that owns the action
  and Hotkey System, open Hotkey System from the bar, select the action, click
  **Set** and press the new shortcut. Shortcuts apply in the owning plugin's
  focused in-game view. The original editor requires its matching
  Microsoft Managed DirectX runtime. SQLite-based plugins also need the
  matching System.Data.SQLite.dll in their installation folder.

- **Virindi Window Tool** opens from the plugin bar. Its original `/vwt capture <name>`
  and `/vwt apply <name>` commands save and restore the supported game panels.
  The bridge maps 16 retail window IDs and stores the plugin's profiles in its
  private settings folder. Restoring another helper's VVS windows remains unsupported.
- **ThwargFilter** can be enabled in the Windows Decal catalog. The original
  filter handles `/tf help`, sends chat commands through the client, and uses
  the server roster for next-character selection. Local replay covers these
  paths. External ThwargLauncher heartbeat and team communication remain unverified.
- **Decal Hotkey System** SDK registrations feed the in-game binding service.
  Plugins receive the assigned key, modifier state and consumable hotkey event.
  The native DHS editor still requires the retail Decal Core, hooks and InjectService.
- **TreeStats** opens from the plugin bar. The original 1.2.1 and 1.2.3
  DLLs can add and remove tracked characters and build their reports from the
  character's attributes, vitals, skills and allegiance.
- **Virindi Integrator2 Beta** opens its original four-tab panel from the plugin
  bar on Windows. Install its matching SQLite provider beside the DLL and keep
  Virindi Tank installed. Integrator uses a private settings database and can
  open while its server is unreachable. Authenticated route, target and spell
  calls to the running vTank instance still require a cross-host bridge.
- **Virindi Automatic Updates Filter** has offline coverage for its original
  status HUD, manifest reader and rejection of an invalid archive signature.
  Its VVS bootstrap and signed package installation are still outside the
  supported in-game filter lifecycle.

Bitmap HUDs such as GoArrow receive absolute client mouse coordinates, with
the pointer transform held steady for a drag. Delayed position updates from
the helper therefore cannot amplify or reverse that drag. vTank Advanced
Options collapses its empty description area; selecting a setting restores
the original help text, and resizing continues to expand its option lists.
`Test-Host.ps1` covers HUD drag input, fair ID scheduling and character reset.
`Test-RegisteredViews.ps1` exercises the original GlobalInventory DLL, its bar
entry, character snapshot and inventory search. `Test-VirindiActions.ps1`
checks Advanced Options collapse, descriptions and resize behavior alongside
vTank's action regressions. `ACE.Plugins.Decal.HudDrag` tests delayed native
HUD placement at non-default DPI; `ACE.Plugins.Decal.InGameViews` with
`-DecalResizeFrames=<action-test output>` verifies rendered list expansion.
These checks use isolated profiles and synthetic game data.

### VT MiniRemote and VVS coverage

The original **VT MiniRemote** is supplied by **Virindi HUDs**, rather than
the vTank DLL. Its own window sets `ShowInBar=false`; retail enables it from
the Virindi HUDs settings. Its buttons use the running vTank instance's
external interface, and its indicators subscribe to vTank's profile and macro
state changes. Loading another copy of the vTank library would not connect
those controls to the player's running macro.

Enable **Virindi Tank** and **Virindi HUDs** in **Plugin Manager → Decal plugins**.
The game bar then includes **VT MiniRemote**, using the original tank artwork.
Click it to show or hide the original remote. Its enabled choice is saved in
AC:Unreal's private HUDs settings. It can be opened before vTank starts; its
controls connect when vTank becomes available for the same character.

MiniRemote controls the running original vTank's macro, buffing, combat,
navigation, looting, meta, follow-around-corners and target lock settings.
It also opens the main vTank window and supports Force Buff, Cancel Force Buff
and following a selected player. Changes made in vTank update the remote's
indicators. Enable **Virindi Item Tool** to supply its configured components
to the original **ItemTool Comps HUD**.

Services use the existing game-to-helper pipes. Each plugin stays in its own
process; calls execute on the owning plugin's UI thread. The game only shares
services within the same client, character and server. Logout, stopped hosts
and stale login generations invalidate the connection. HUDs reloads between
characters so its original Login handler cannot duplicate controls.

VVS compatibility is partial. The installed vTank, GoArrow and Virindi Sense
DLLs have matching VVS member signatures and offline interaction coverage,
but that does not establish complete VVS behavior. The HUDs paths now implement
`DxTexture`, `HudEmulator`, chat filtering, custom title-bar buttons,
image-stack text and clearing, mouse coordinates, focus/draw-state events,
ghosting and click-through. HUD render targets preserve alpha and clipping,
and cached textures refresh when asynchronously requested DAT artwork arrives.
Status icons use retail's white border mask for highlights and color borders.
Object-anchored labels and icons follow their world objects. Standalone
`DxHud` textures and VVS views use their plugin-assigned drawing priority.
Pinning a view lowers its priority by ten. Clicking a window brings it to
the front of its priority group. Plugins can disable pinning, minimizing
or opacity changes. Skins that show the opacity buttons adjust the view
in steps of 25 between 40 and 255. The minimize button hides the view
while its plugin keeps running.

## Linux and mobile

On Windows, open **Plugin Manager → Decal catalog → Export portable plugin catalog**. The result is
`Saved/ClientPlugins/Exports/decal-plugins.json`. It contains registration
IDs, names, class names, DLL filenames and retail enabled flags. No plugin
binaries, profiles or absolute Windows paths are included.

Copy the contents of that file, then open **Plugins → Decal catalog →
Paste portable catalog** on mobile, or the same page in the desktop Plugin
Manager. Alternatively place the file in `Saved/ClientPlugins` and reopen the
page. Pasting replaces the previous portable catalog. Windows registrations
take precedence. On a Windows machine without Decal, a catalog entry can
locate its local DLL at `Saved/ClientPlugins/Decal/{GUID}/filename.dll`.

The helper supplies `Software\Decal\Plugins` lookups from this merged catalog.
Plugins can enumerate the GUID subkeys and read their names, class, filename,
local path and enabled flag. Unknown keys and missing values stay absent.
A native Linux or mobile client can read the catalog today and use UCM and
Waypoint with the player's profiles and atlas. Running the original Windows
DLLs on those platforms still requires a compatible executable host and
implementations of the plugin's window, drawing and game services.

## Developer verification

Build the helper with the .NET SDK and .NET Framework 4.8 targeting pack.
Windows packaging runs the same script automatically. For an editor build
from the repository root, use PowerShell 7.

```powershell
./Unreal/Build/Decal/Build-Host.ps1
./Unreal/Build/Decal/Tests/Test-Host.ps1 -ViewService 'C:/Games/VirindiPlugins/VirindiViewService/VirindiViewService.dll'
```

Run `Unreal/Build/Decal/Tests/Get-RetailHookCoverage.ps1` to compare the
public and protected event signatures in the installed adapter with the
built helper. Pass an array of DLL paths to `-PluginDll` to identify direct
subscriptions and event attributes without executing those plugins.
Reflection-based registrations can be missed. Use `Test-Host.ps1` to verify
callback order, message fields and control behavior with SDK-built fixtures.

Only the test needs an installed SDK. Pass `-Adapter` to the test script if
Decal.Adapter.dll is elsewhere. Run the editor automation group
`ACE.Plugins.Decal` with `-TestDecalTransport` to exercise the SDK fixture
over client pipes. Optional `-DecalRoute=` and `-DecalAtlas=` paths exercise
a route and a locations XML in an isolated profile directory.

For an offline test of trusted original DLLs, also pass `-TestDecalTables`
and `-RetailDatDir=<your game directory>` to the editor run. Then run
`Test-OriginalPlugins.ps1 -Tank <utank2-i.dll> -GoArrow <GoArrow.dll>` from
the Decal tests directory. The driver uses synthetic character data and
private test profiles, blocks the plugins' HTTP update checks, visits main
tabs, checks macro commands, HUD painting and destination persistence,
and verifies both source DLL hashes. To test in-game rendering, run the editor
automation with `-TestDecalOriginalViews` after that capture, then run
`Test-OriginalPlugins.ps1` again with `-ReplayInGameView`. This replays clicks
from the Slate tabs into each original DLL and checks panel close and reopen. It does not sandbox arbitrary code.

With the exported DAT tables present, run
`Test-VirindiActions.ps1 -Tank <utank2-i.dll> -ItemTool <VirindiItemTool.dll>`
from the same directory. This exercises buff ranks and active effects, monster appraisal, nested inventory, profile selection, Classic Looter and Item Tool actions using the installed DLLs.

To check the other registered views, run `Test-RegisteredViews.ps1 -PluginDll`
with an array of trusted original DLL paths. Run editor automation
`ACE.Plugins.Decal` with `-TestDecalOriginalBars` after capturing the
registrations and running the original vTank test. Repeat the registered-view
test with `-ReplayToolbar`. It replays the actual Slate button commands and
exercises the DLLs with isolated profiles and synthetic world data.
Run the original vTank test again with `-VerifyEditedBinding` to check
that the shortcut edited by Virindi Hotkey System reaches vTank.

`Test-SharedPlugins.ps1` runs the original HUDs, vTank and Item Tool DLLs in
separate helpers with isolated profiles and synthetic world data. It verifies
MiniRemote's actual vTank settings, start/stop, force-buff, follow and target-lock
calls, reverse notifications, component sharing, bar visibility, saved enablement
and reconnect. `Test-HudsDrawing.ps1` checks alpha, clipping, cached DAT textures,
view-relative mouse events and text metrics. Run `ACE.Plugins.Decal.SharedServices`
for native client/character/server isolation, and `ACE.Plugins.Decal.Huds` with
`-DecalHudsFrames=<shared-test output>` and `-RetailDatDir=<game directory>` to
render the original views and click their native bar and MiniRemote controls.
These are deterministic offline checks, not a live hunt.

Pass `-MagTools <MagTools.dll>` to `Test-SharedPlugins.ps1` to exercise its
original item-info looter call, independent large profile transfer, malformed
profile rejection, Item Tool purchase and busy/idle events, and provider
logout/reconnect. `-PortalDat <client_portal.dat>` also compares spell metadata
with the installed retail FileService parser. `Test-Host.ps1` verifies the
vendor, movement and trade APIs against the retail SDK.

Add `-Oracle <OracleOfDereth.dll>` to the shared test to check the plugin
bar, fellowship data, `/od vtank` output and provider reconnect. Include
`-MagTools` to test a change of loot profile during the session.
`Test-PluginLibraries.ps1` builds unrelated test DLLs and checks a renamed
Decal registration, a nested dependency and saved fingerprint invalidation.

The host tests run the installed Decal message parser and AC:Unreal's parser
on the same payloads. Coverage includes both directions, the installed opcode
and game-event dictionary, nested collections, raw field slices, case-insensitive
field names and unknown opcodes. Login fixtures exercise each identifier-table
flag individually and both together. The Echo Filter exposes the flag values
and table names that the installed Decal dictionary returns for the same bytes.
An SDK fixture also reads the callback buffer
from `MessageProcessed`. Plugins activated after login receive a reconstructed
character description with attribute and vital records, character options,
spell bars, shortcuts, desired components and spellbook filters. Its values
come from the current session. Server-specific fields outside the reconstructed
description require the original message.

The WorldFilter trade events covered by fixtures are `EnterTrade`, `AddTradeItem`,
`AcceptTrade`, `DeclineTrade`, `ResetTrade`, `FailToAddTradeItem` and `EndTrade`.
The fixtures check the callback arguments and their occurrence count. Server
acceptance of a trade requires a live game session.

`Test-RegisteredViews.ps1 -PluginDll <MagTools.dll>` exercises the original
bar/view, input addressed to a test game window, item/trade/fellowship
commands, and chat/status filtering. `Test-MagFilter.ps1 -Dll <MagFilter.dll>`
exercises FPS settings and login queues against a changing roster.
`ACE.Plugins.Decal.MagCompatibility` checks the native selector, frame caps,
ordered chat suppression and timeout behavior. These offline checks do not
verify every hotkey, server transaction, alert or log entry in a live session.

### Legacy update services

GoArrow 2.5's dungeon-map URL at `ac.lastalias.com/maps` no longer serves its
index. In the GoArrow helper only, those requests use the preserved ACMaps
archive from [AsheronsCall-VTGoArrow](https://github.com/kaldorgreybear/AsheronsCall-VTGoArrow).
The first missing-map request downloads approximately 23 MB over HTTPS, checks
the pinned archive's SHA-256, and caches it in the private GoArrow profile's
`.cache` directory. Subsequent dungeon maps work offline. Existing valid maps
and indexes no longer expire. This is preserved historical data, not a current
map update service; an absent dungeon still reports that its map is unavailable.
Custom atlas URLs and the retail installation remain unchanged.

Hosted vTank skips its automatic plugin version check and opens its private
GameInfoDB at login. vTank can also load the default database embedded in its
DLL. In both cases it initializes its inventory lookups and notifies subscribers
that the database is ready. The database keeps its original update date.
An explicit `/vt getdb` uses the original Virindi service and response parser,
with five-second connection and read timeouts. If the request fails, vTank
reports the failure and continues using its loaded data.
Plugin output addressed to a particular chat window goes to that window.

`Test-PluginDownloads.ps1 -MapArchive <preserved ZIP>` checks offline cache,
async WebClient completion, cancellation, missing maps, integrity rejection and
bounded update settings. `-LiveDownload` verifies the actual pinned HTTPS
download in a separate test profile. `Test-OriginalPlugins.ps1` also accepts
`-MapArchive <preserved ZIP>` to exercise the original GoArrow DLL's index and
map callbacks and aged-cache reuse. Its vTank check verifies that the database
is ready at login with zero update requests and remains usable after an explicit
offline `/vt getdb` attempt.
