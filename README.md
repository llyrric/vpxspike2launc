# SPIKE 2 Launch (VPX 10.9 plugin)

Lets the VPX 10.9 built-in front end start SPIKE 2 tables.

Standalone VPX 10.9 cannot run them: the SPIKE 2 VPX app (github ajbergh/spike2-vpx) must boot
the Stern emulator with the game's SD image and then open the "(PAD)" table in the Legacy VPX
build. When a table paired in the SPIKE 2 app is started from the front end, this plugin starts
`spike2-handoff.ps1`, which starts the game at once with the app's own launcher
(`Play-Spike2Vpx.ps1 -Card -Table -AppGame`, as its exported .bat files do). VPX stays on the table (its playfield and
backglass are the loading screen) with "Loading <table folder> in SPIKE 2 VPX - <step> (N s)" and
the buttons ignored. (Not the front end: it polls the buttons directly, so a plugin cannot block
the wheel, and table -> front end recreates the windows, flashing the desktop.) The script reports steps in `handoff.status`; when SPIKE 2's
"Visual Pinball Player" window is visible it writes `ready` and the plugin closes VPX with `QuitPlayer 3` (close app). If SPIKE 2
fails first, it writes `failed|why`: the plugin shows it and goes back to the front end. After the
game the script starts VPX again, so the front end comes back on the same table.

SPIKE 2 tables = the `games` pairings in `%LOCALAPPDATA%\Spike2Vpx\setup.json`: the (PAD) table,
any other .vpx in its folder, and hard links to those elsewhere (the old Tables folder copies).
The plugin does nothing in the VPX that setup.json's `vpx_exe` names (the Legacy build).

- Build: `cmake -S . -B build -G "Visual Studio 17 2022" -A x64` then `cmake --build build --config Release`
- Install: copy `build\Release\plugin-spike2launch64.dll`, `package\plugin.cfg` and
  `package\spike2-handoff.ps1` to `E:\pinball files\VPX 10.9\plugins\spike2launch` (NOT the Legacy build).
- Enable: `VPX 10.9 settings to install\Enable SPIKE 2 Launch plugin.cmd` ([Plugin.Spike2Launch] Enable = 1).
- Logs: vpinball.log (decision) and `plugins\spike2launch\spike2launch.log` (handoff),
  `spike2-last-run*.txt` (SPIKE 2 launcher output of the last game).
- `build\Release\match_test.exe <table.vpx>...` prints which game each table would hand off to.
