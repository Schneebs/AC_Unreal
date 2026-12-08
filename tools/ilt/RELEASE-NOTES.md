# AC:Unreal (Leaftide) v17001

AC:Unreal (Leaftide) is Thwargle's AC:Unreal 2026.11.27 (release 170) with a few additions. It installs
beside the standard AC:Unreal and does not replace it. All credit for AC:Unreal and AC:VR goes to
Thwargle (https://thwargle.com/unreal/).

## What's different from the standard client

- **Enhanced world (off by default).** Graphics Options has one Enhanced world switch (restart to apply).
  With it off, the world looks exactly like standard AC:Unreal. With it on you can pick:
  - Terrain and grass: the new ground shader and denser grass.
  - Trees: refined trees, broadleaf and conifers.
  - Interiors: the Facility Hub and matching furniture.
  Water depth and the extra ground cover aren't in this build yet.
- **Plugins.** Plugins can now take roles (quest tracker, global variables, a mini window) and a chat
  alias such as `/ub`, so plugins like UtilityBelt install as ordinary plugins.
- **Updates.** The in-game updater gets new versions from github.com/Schneebs/AC_Unreal instead of
  thwargle.com.

## Install

Run `AC-Unreal-Setup-v17001.exe`. It installs to `%LOCALAPPDATA%\Programs\ACUnreal-Leaftide`. You still
need your own updated Asheron's Call DAT files and a server account. The installer is not code-signed,
so Windows SmartScreen may ask you to confirm.

Leaftide keeps its own settings, saved logins and plugins, separate from the standard AC:Unreal. To
bring yours over, tick "Copy my settings, saved logins and plugins from AC:Unreal" at the end of the
install, or later use **Copy settings from AC:Unreal** in the Start menu. It copies graphics and key
settings, saved logins, the journal and your plugins. Anything it replaces is backed up first
(`ACUnreal\Saved\ProfileBackups`). Close Leaftide before copying.

## Checksums

See `SHA256SUMS.txt`.
