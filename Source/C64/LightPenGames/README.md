# Light pen games

Two small games played with a light pen, to show what the TR+'s USB Light Pen Special IO can do. On a TR+ both are in the TR menu's Games folder; each is also a plain `.prg` that runs with a real light pen.

| Program | Game |
|:--|:--|
| `CJeweled.prg` | **C=jeweled**, a gem-matching puzzle. Tap a gem, then tap a neighbor (or drag onto it) to swap them; a swap that lines up three or more of a kind clears them, and falls that line up more are chains worth more. 30 moves a game. |
| `AngryBreads.prg` | **Angry Breads**, a catapult game. Press on the loaf in the sling, pull it back and let go; the dots show where it will fly. Land it in the bin from the top, six bins in all, from a wide one on open ground to a narrow one behind a wall. The score is how many loaves it took. |

## Playing on a TR+
Pick either game in the TR menu's **Games** folder: it starts with the **USB Light Pen** Special IO set. Touch the screen, or hold the mouse's left button, where you would press. The games draw no pointer, so with a touch screen calibrate it first in **Utilities → Light Pen Setup**. A `.prg` loaded from SD or USB needs Special IO set to USB Light Pen first.

Neither game changes the TR's dithering setting. C=jeweled uses each read as it comes, so with dithering on a tap near a cell's edge can land 8 pixels to either side. Angry Breads averages the last 8 reads for the pull's X, which with dithering on brings the TR's 8-pixel steps down to about 2 pixels.

## How they read the pen
Both read it the plain way, so a real light pen works too: once a frame, after the VIC's raster flag says the frame's visible part has passed, they check the light pen flag (`$D019` bit 3) and read `$D013`/`$D014` when it is set. The pen counts as down while it latches and as lifted after 3 frames in a row with no latch. They wait on the raster flag rather than comparing `$D012`, because the CPU sees no lines go by while the TR holds the bus to strike. See [TR_Light_Pen.md](../../../docs/TR_Light_Pen.md).

The shared code is [`source/Common.asm`](source/Common.asm).

## Building
`npm run build:c64 -- --project LightPenGames` writes both to `build/` and their headers to `Source/Teensy/TRMenuFiles/ROMs/`, where `MainMenuItems.h` puts them in the Games folder on the TR+ only (`Fab04_FullDMACapable`).
