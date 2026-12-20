# Light pen games

Two small games played with a light pen, to show what the TR+'s USB Mouse Light Pen can do. Each is a plain `.prg`: neither is embedded in the firmware.

| Program | Game |
|:--|:--|
| `PrismPop.prg` | A gem-matching puzzle. Tap a gem, then tap a neighbor (or drag onto it) to swap them; a swap that lines up three or more of a kind clears them, and falls that line up more are chains worth more. 30 moves a game. |
| `LoafLob.prg` | A catapult game. Press on the loaf in the sling, pull it back and let go; the dots show where it will fly. Land it in the bin from the top, six bins in all, from a wide one on open ground to a narrow one behind a wall. The score is how many loaves it took. |

## Playing on a TR+
Set Special IO to **USB Mouse Light Pen** and launch the `.prg` from the TR menu. Move the mouse to move the cursor (black or yellow while the button is up), and hold the left button to touch the screen (the cursor turns white).

Prism Pop turns the TR's dithering off, since it uses each read as it comes. Loaf Lob turns it on and averages the last 8 reads for the pull's X, which brings the TR's 8-pixel steps down to about 2 pixels.

## How they read the pen
Both read it the plain way, so a real light pen works too: once a frame, after the VIC's raster flag says the frame's visible part has passed, they check the light pen flag (`$D019` bit 3) and read `$D013`/`$D014` when it is set. The pen counts as down while it latches and as lifted after 3 frames in a row with no latch. They wait on the raster flag rather than comparing `$D012`, because the CPU sees no lines go by while the TR holds the bus to strike. See [TR_Light_Pen.md](../../../docs/TR_Light_Pen.md).

The shared code is [`source/Common.asm`](source/Common.asm).

## Building
`npm run build:c64 -- --project LightPenGames` writes both to `build/`.
