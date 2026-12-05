# Facility Hub wall and table test

Use Facility Hub Recall and walk to the table beside the stone wall in the arrival room (`0x8A020212`). Compare the stone flakes above the gold trim, the original wood grain, and the front corner of the tabletop against the floor.

| Client | Enhanced | Stock |
| --- | --- | --- |
| Retail with Decal | Set the test account's ThwargLauncher executable to `Unreal\Saved\OneWallTest\Facility-v2.building\acclient.exe` and launch. | Select `Unreal\Saved\OneWallTest\Retail-994\acclient.exe` and relaunch. |
| AC:Unreal | Run `Unreal-Wall-Test.cmd` and press **E**. | Press **S** or wait five seconds for stock 994. |

Both clients read the wall and table from the selected DAT directory. Use two different accounts on the same server for a simultaneous comparison.

In Unreal, open **Video settings** and enable **Enhanced Facility Hub**. The setting defaults to off and saves immediately. Inside the Hub, close chat and press **Shift+F6** to toggle it or **Shift+F9** to restore the original look. The setting also works in a normal Unreal launch. Choose stock 994 in the launcher to compare both looks using the original DAT artwork.

For the torch comparison, set **Dynamic lights** to **Full**, set **Shadows** to **High**, turn **Uniform dungeon lighting** off, and apply. Both settings use the original animated flame. Enhanced mode fades the surrounding glow smoothly to transparent, and the sconce casts amber light onto nearby surfaces. Start at the arrival tables and watch the shadow below the tabletop. In the stone passages, look at the faces of the blocks nearest a torch and follow the light down to the floor. The setting carries into rooms as they stream.

The earlier turquoise diamond and oak inlay were visual markers for the texture-replacement prototype.

With Reawakener's three-face Mosswart Mask look equipped, press **Shift+F3** to apply the approved rounded sculpt to the helmet and both shoulders using their original DAT paint and material. Press it again to restore the original shapes. The set starts off. Chat reports how many matching pieces are equipped.

With the full set on, enter `ace.FacilityMask.GeometryOnly 0` to try the external HD paint and finish, or `ace.FacilityMask.GeometryOnly 1` to return to the default DAT paint. Either launcher DAT choice supports both modes.

With the full set off, press **Shift+F7** to toggle the character's left shoulder between rounded and original. Compare the outer edge from behind, then orbit to the front and check the painted face and the horn tips. The right shoulder provides a stock reference. Each toggle reports its state in local chat.

Press **Shift+F5** to toggle the sculpted face on the left shoulder. A raised brow and muzzle, recessed eye sockets and rounded cheek ridges follow the original paint. Stand beside a sconce and turn to a three-quarter view to see the muzzle in profile. **Shift+F7** separately controls the curvature of the underlying shell.

For the paint comparison, face the character and zoom in on the yellow eyes. The same **Shift+F5** preview sharpens the pupils, lids and mouth at close range. The original texture filtering gradually takes over as you zoom out.

**Shift+F4** compares original DAT paint with the optional external **MosswartMaskHD.png** on the sculpted left shoulder. The first press enables the sculpt if needed. Turn toward a Facility Hub sconce and hold the camera still to compare the forehead scales and cheek creases. Both sides in the automated comparison use the same material, geometry and torch.

For the shape comparison, enable the HD paint with **Shift+F4**. The default, `ace.FacilityMask.DeepBrow 1`, uses the overhanging brow and recessed eyes. Enter `ace.FacilityMask.DeepBrow 2` to try shallow relief within the painted brow and cheek, or use mode 1 to return to the default. Mode 0 selects the earliest sculpt.

<details>
<summary>HD mask artwork and generation prompt</summary>

The built-in ImageGen editor used the central 96 × 64 pixels of the original 256 × 64 DAT atlas as its reference. The generated face was matched to the local colors of the original and feathered into the 2048 × 512 atlas. The outer wrap uses the original artwork.

> Restore this exact Asheron's Call Mosswart mask paint as a finely detailed 1536 by 1024 diffuse texture. This bitmap is the flat central crop of a UV atlas. Keep every landmark registered to the input pixels: identical green pigment, short wide face, heavy V brow, small yellow eyes with vertical black pupils at the same sizes and positions, closed mouth, pale fang marks, and the same lighting and color masses. Bring out organic pebbled hide on the forehead and cheeks: crisp irregular small scales, shallow creases following the brow and cheek, worn raised edges and subtle pores. Make the fine detail legible at game scale. Use the whole canvas edge to edge, exactly the same crop and proportions. No new anatomy, horns, ornament, extra teeth, strong highlights, cast shadows, text, border, background, or 3D presentation. Deliver one flat opaque color texture only.

</details>

<details>
<summary>Archived oak inlay prototype</summary>

The built-in ImageGen tool used the original tabletop diffuse texture as a reference with this prompt.

> Create a production game diffuse albedo texture for a restored old Asheron's Call oak trestle table, based on the attached original square texture. Orthographic square texture tile filled edge to edge with exactly three horizontal warm midtone honey-brown, quarter-sawn oak planks. Preserve original orientation and seam positions at y=1/3 and 2/3. Fine realistic oak medullary grain, subtle worn lighter edges along boards, soft nicks and gently burnished patches, subdued natural color differences. A single small but clearly readable dark walnut butterfly/bow-tie joinery inlay bridging a short split on the middle plank around x=66%, y=39%, so this can serve as a visual validation mark. Matte flat diffuse surface color, evenly illuminated, no cast shadows, no broad vignette, no gloss baked in, no perspective, no frame or borders, no text, no additional hardware. Square seamless left to right. Texture only, no scene or object.

</details>
