# SPIKE 2 Launch

A [Visual Pinball X 10.9](https://github.com/vpinball/vpinball) plugin that lets VPX's built-in front end start **SPIKE 2**
tables. Pick one like any other table: it opens through the [SPIKE 2 VPX app](https://github.com/ajbergh/spike2-vpx), and
when you quit, you are back in the front end on the same table.

VPX cannot run these tables alone. The SPIKE 2 VPX app must first boot the game from its SD card image, then open the "(PAD)"
table in a VPX of its own. This plugin does the handover.

## Requirements

- Windows 64-bit and Visual Pinball X **10.9**, with its built-in front end set up (tested on 10.9.0 Beta, Rev. 7328).
- The [SPIKE 2 VPX app](https://github.com/ajbergh/spike2-vpx), installed for your user in its normal place
  (`%LOCALAPPDATA%\Programs\SPIKE 2 VPX`), with your own game images. Tested with app version 0.8.5.
- **Two separate VPX programs:** the one with your front end, and the one the SPIKE 2 app uses. The plugin does nothing
  when the app is set to the same `.exe` as the front end.

## Install

### 1. Get your games working in the SPIKE 2 app first

In the app, pair each game image with its (PAD) table and **play it once from the app**. The plugin uses those pairings and
the app's own launcher, so a game that does not start from the app will not start from the front end either.

### 2. Download

Get `SPIKE2Launch.zip` from the [latest release](https://github.com/llyrric/vpxspike2launc/releases/latest). Before you extract it, right-click the zip,
choose Properties, tick **Unblock** if it is there, and press OK. (Or [build it yourself](#build-it-yourself).)

### 3. Copy to VPX

Close VPX. Extract the zip and copy the `spike2launch` folder in it to the `plugins` folder of the VPX folder **with your front end**, not the one the SPIKE 2 app uses.
You then have, for example, `C:\vPinball\VPX 10.9\plugins\spike2launch\plugin.cfg`.

The plugin writes its log and status files in that folder, so your Windows user must be allowed to write there.

### 4. Turn it on

With VPX closed, open `%APPDATA%\VPinballX\10.9\VPinballX.ini` in Notepad and add this at the end (if the section is
already there, only set `Enable`):

```ini
[Plugin.Spike2Launch]
Enable = 1
```

### 5. Put the tables in the front end

The SPIKE 2 tables must be in a folder your front end shows. These all count as the SPIKE 2 game:

- the (PAD) table you paired in the app,
- any other `.vpx` in that table's folder,
- a hard link to one of those in another folder. A normal copy elsewhere does not count.

### 6. Check it

`match_test.exe` (in the zip, next to the plugin folder) shows which game a table would start, without starting it. In PowerShell, in
the folder where you extracted the zip:

```powershell
.\match_test.exe "C:\vPinball\Tables\Deadpool\Deadpool (PAD).vpx"
```

Then start the table from the front end.

## What you see

1. The table opens and shows "Loading *table* in SPIKE 2 VPX", with the current step and the seconds. Buttons are ignored meanwhile.
2. When the game's window is up, the front end's VPX closes and you play.
3. Quit the game as usual. VPX starts again and the front end returns to the same table.

If the game cannot start, the reason is shown on the playfield and you go back to the front end. It gives up after 4 minutes.

There are no settings to change: the games come from the app's pairings in `%LOCALAPPDATA%\Spike2Vpx\setup.json`.

## Troubleshooting

| Problem | Try |
|---|---|
| The table opens as a normal table, with no loading message | It is not paired, or not in the paired table's folder: check with `match_test`. Also check `Enable = 1`, and that the app does not use this same VPX |
| "no pairing for ..." | Pair the game again in the SPIKE 2 app |
| "SPIKE 2 VPX launcher not found" | Install the app in its normal place: the plugin needs `%LOCALAPPDATA%\Programs\SPIKE 2 VPX\Play-Spike2Vpx.ps1` |
| "SPIKE 2 stopped: ..." | Start the game from the app: the problem is usually the same there |

Logs, in `plugins\spike2launch`:

- `spike2launch.log`: every step of the handover
- `spike2-last-run.txt` and `spike2-last-run-errors.txt`: what the app's launcher said for the last game

The plugin's own decision ("is this a SPIKE 2 table?") is in `%APPDATA%\VPinballX\10.9\vpinball.log`; look for `Spike2Launch`.

## Build it yourself

You need [Visual Studio 2022](https://visualstudio.microsoft.com/) with "Desktop development with C++",
[CMake](https://cmake.org/) 3.20 or newer, and [Git](https://git-scm.com/).

In PowerShell:

```powershell
git clone https://github.com/llyrric/vpxspike2launc.git
cd vpxspike2launc
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The plugin is now `build\Release\plugin-spike2launch64.dll`. The VPX plugin headers it needs are included.

Then close VPX and copy the files, in the same PowerShell window. Change the first line to the VPX folder **with your front end**, not the one the SPIKE 2 app uses:

```powershell
$vpx = "C:\vPinball\VPX 10.9"
$to = "$vpx\plugins\spike2launch"
New-Item -ItemType Directory -Force $to
Copy-Item build\Release\plugin-spike2launch64.dll, package\plugin.cfg, package\spike2-handoff.ps1 $to
```

## Update or remove

- **Update:** close VPX, download the latest release (or run `git pull` and build again) and copy the three files again.
- **Turn off:** set `Enable = 0` in `VPinballX.ini`. **Remove:** also delete the `plugins\spike2launch` folder.

## How it works

When a table starts, the plugin looks it up in the app's pairings. For a SPIKE 2 game it runs `spike2-handoff.ps1`, which starts
the app's launcher (`Play-Spike2Vpx.ps1 -Card -Table -AppGame`) and reports its steps in `handoff.status`. Once the game's
"Visual Pinball Player" window is visible, the plugin closes VPX (the script forces it after 8 seconds). After the game the
script starts VPX again with its original arguments.

The table itself is the loading screen because the front end reads the buttons directly, so a plugin cannot block them
there, and switching back to it would flash the desktop.

## License

GPL-3.0-or-later, see [LICENSE](LICENSE). The headers in `third_party` come from the plugin SDK of
[VPX](https://github.com/vpinball/vpinball) and keep their own license headers.
