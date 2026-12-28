# TDrive Copy Utility

The TDrive Copy Utility (TDCOPY) copies files, or whole 1541 disks sector by sector, between any two drive units: a real drive on the
serial bus, the TDrive SD drive or the TDrive USB drive. It works in either direction, so it can put a `.d64` image from the SD card onto a
real floppy, turn a floppy into a new `.d64` on the card, or copy files from the SD card to the USB stick.

## Starting it

In the TR menu, press `F1` (Teensy Memory), open **Utilities** and select **TDrive Copy Utility**. It runs with your default Special IO
set when that set includes TDrive, so the SD and USB drives answer at the numbers TDrive gives them. Without TDrive it still copies between
real drives.

Turn on any real drive you want to use, with its disk in, before you start it. The screen uses the TR menu's colors. The menu offers
`F` to copy files, `D` to copy a whole disk sector by sector, and `Q` to quit, which returns to BASIC with the colors you had before.

Both copy modes ask for a source unit (default 8) and a destination unit (default: the SD drive), and check that both answer. Type both
numbers for any other pair, for example 8 and 9 for SD to USB when there is no real drive.

## Copying files (`F`)

The utility lists the source disk's PRG, SEQ and USR files, 20 lines at a time, and asks what to copy: `A` for all of them, or numbers
such as `1,3,5-8`. RETURN goes back to the menu. Files that already exist on the destination are skipped, unless you answer `Y` to
"replace existing".

Files are copied 2 KB at a time, and the destination's error channel is checked after every chunk. A full disk or a failed write stops that
file and removes the partial copy. RUN/STOP stops after the current chunk. A TDrive source or destination needs an image mounted (`CD:`).
REL files are not listed, and names containing `* , : = ?` are skipped.

## Copying a whole disk (`D`)

The utility copies all 683 sectors of a 35-track 1541 disk, one at a time, with the drives' own block commands (`U1` on the source,
`B-P` and `U2` on the destination). Any two units work, and nothing beyond what the drive already does is needed.

* A TDrive **source** asks for an image to mount first, such as `/GAMES/GAME.D64` (any path `CD:` takes). RETURN uses the image already
  mounted.
* A TDrive **destination** asks for the name of a new image (`GAME` or `GAME.D64`, made in the current folder or the path given). An
  existing file is left alone. RETURN instead writes over the mounted image, after you answer `Y`.
* A real **destination** offers `F` to format the disk first with the source's disk name and ID, `W` to write onto the disk as it is (it
  must already be formatted), or `Q` to cancel.
* If the source's track 18 sector 0 doesn't look like a single-sided 1541 disk (a `.d71`, a `.d81` or an unusual disk), the utility asks
  before it copies 35 tracks.

While it copies, the screen shows a map of the disk, with one column per track (1-35) and one row per sector (0-20). `+` marks the sector
being copied, a ball one that is done, and a reversed digit a read error (the last digit of its error number, such as `3` for
`23,READ ERROR`).

A read error is counted, and the sector is written as the drive gave it (a 1541 keeps the data of a `23`), so a damaged floppy comes
over as far as it can be read. The copy has no error table, so copy protection that checks for those errors will fail. A write error, a
failed transfer or RUN/STOP ends the copy and names the sector. At the end the destination gets an `I` command, so it reads the new BAM.

Disks whose loaders or copy protection rely on their own drive code still need sectors in the standard format to come out right: there is
no GCR, half-track or `.g64` support.

Through the KERNAL's serial routines a real 1541 moves about one sector a second each way, so a whole disk is expected to take 10 to 15
minutes. That is an estimate: the copy hasn't been timed on hardware yet.

## Memory

The utility loads at `$0801` and uses memory up to `$27FF` for its code, `$2800-$3FFF` for its tables and `$C000-$C7FF` as its copy buffer.

## For developers

The source is `Source/C64/TDriveCopy/tdcopy.asm` (ACME), built into the menu's `tdcopy.prg.h` by `tools/build-c64.mjs`.
`tools/c64/tdcopy-run.test.mjs` runs that build on the in-repo 6502 against the TDrive engine on two units. Tests that need a true-drive
1541 in VICE stay in teensyrom-tdrive.
