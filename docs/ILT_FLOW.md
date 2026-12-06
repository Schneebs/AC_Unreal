# AC:Unreal (Leaftide): build, release and upstream flow

Decided with Caleb, 2026-12-05:
- `Schneebs/AC_Unreal`: `master` mirrors Thwargle; `ilt/main` = master + our work = the Leaftide build.
- Graphics sit behind one "Enhanced world" setting, **off by default**. Off = stock Thwargle.
- Windows only (desktop + PC VR) for now.
- Updates and downloads stay on GitHub: release.json on an `ilt-feed` branch, installers on GitHub Releases. The server site links to the release page.
- Name "AC:Unreal (Leaftide)", installed beside stock and crediting Thwargle.
- Client changes the UB port needs go to Thwargle for everyone. UB-only code lives in Caleb's own UB repo.
- Everything that leaves this PC (push, release, PR) waits for Caleb's OK, one at a time.

## Phase 0: done (local)
`ilt/main` 327a1dee9: Thwargle 170 + graphics + grass-perf + interiors + the Enhanced world switch.
It builds, and `-nullrhi` boots with the switch off and on pass the `ACE.EnhancedWorld.*` tests.

## Phase 1: make it work for players (local)
1. Bake the editor-only materials: ground study, water depth, tree/broadleaf/bush, boulders,
   Facility armor and pilot. They get added to `GetRuntimeMaterialParents()` and saved by
   `ACEPrepareRuntimeMaterialsCommandlet` into `/Game/ACE/RuntimeMaterials`. Cooked builds load
   them, and the `WITH_EDITOR` gates go.
2. Clearer settings. Under Graphics Options:
   ```
   [ ] Enhanced world                       (restart to apply)
         Visual style   [Custom v]
         [x] Terrain and grass
         [x] Trees
         [x] Interiors (Facility Hub + matching furniture)
         [ ] Use imported AC2 sky / grass
   ```
   The parts are indented under the switch and greyed out while it's off, with one plain status line.
3. Remove the accidental UB-hook copy from the graphics side, so ilt/main gets those
   changes only from the UB hooks branch (step 6).
4. Test a cooked `BuildCookRun` package (needs the GPU slot, about 2 h): start it with the switch
   off, then on, and take screenshots at the perf-scene spots. Then run the automation suites.

### Phase 1 status (2026-12-06)
- Runs in packaged builds: ground shader, Terrain and grass, Trees (refined trees, broadleaf, conifers),
  boulders, Facility Hub armor/pilot, matching furniture.
- Still editor-only (greyed out in packaged builds): Water (depth needs several parents plus footstep
  wiring), and the enhanced ground's extra cover/rocks.
- Turning Enhanced world on ticks Terrain and grass, Facility Hub and matching furniture. Trees and Water
  stay unticked until the player picks them.
- Settings layout done; UB-hook copy stripped.
- Cooked `BuildCookRun` checked on screen at the a1a3 perf spot: off = stock, 0 errors; on with Trees
  = 0 errors, about the same fps. A headless (`-nullrhi`) packaged run can't test this: the engine
  refuses to build runtime meshes without a renderer.

## Phase 2: release tooling (local)
5. `feat/update-feed-config` off master. The feed URL and download format come from
   `DefaultGame.ini`, defaulting to thwargle.com, and may redirect to
   `release-assets.githubusercontent.com`. Tests included. Doubles as upstream PR #1.
6. ilt/main merges `feat/update-feed-config` and `rebase/ub-hooks-170`, and sets the GitHub feed in the ini.
7. A Leaftide installer script (`Windows-Installer-Leaftide.iss`: new AppId, `ACUnreal-Leaftide` folder),
   a `--windows-only` mode for `Build-Release.py`, and `tools/ilt/Publish-LeaftideRelease.ps1`. The script
   is a dry run by default; with `-Publish` it runs `gh release create` and then updates release.json.
8. Release numbering: Thwargle number x 100 + n (first build = 17001, version 2026.MM.DD.17001).

## Phase 3: first Leaftide release (Caleb's OK at each step)
9. Push `master` (mirror sync) and `ilt/main`.
10. Build the installer, install it in a scratch folder, and boot with the switch off and on.
11. `gh release create ilt-v17001` with the installer and notes, then publish `release.json` on `ilt-feed`.
12. Test: install v17001, publish a v17002 test build, and check that the in-game updater installs it.

## Phase 4: send it upstream (Caleb's OK per PR, one open at a time)
Each PR is a small branch off Thwargle master. It defaults off, carries its own tests, and builds on its own:
1. Update-feed config (generic: any fork can point at its own feed).
2. UB client hooks (`rebase/ub-hooks-170`): corpse-opened flag, XP/luminance earned, merge control, API fields.
3. Enhanced world switch + outdoor post grade.
4. Grass streaming. 5. Trees and broadleaf. 6. Ground shader. 7. Water depth. 8. Facility Hub and interiors.
An accepted PR comes back through `master`, so ilt/main shrinks toward Leaftide-only changes.

## Every Thwargle release (repeatable)
`git fetch upstream` → fast-forward `master` → merge into `ilt/main` → bump to N x 100 + 1 →
run the tests → cooked build → Publish script (dry run) → Caleb OK → publish.
