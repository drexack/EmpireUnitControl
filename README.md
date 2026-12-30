# ETW Unit Control

Modern unit control for the battles of **Empire: Total War 1.5.0.0** (Steam): rotate units in place and
drag them to a new position with a live preview, in the style of later Total War games. It also contains
two campaign fixes: one for a crash after lost elections, and one for AI turns that get slower and slower in
long sessions.

Playing Napoleon: Total War? Use [Napoleon Unit Control](https://github.com/drexack/NapoleonUnitControl), the same battle
controls for that game.

Status: work in progress, tested on one machine with a modded campaign (Imperial Splendour, Expanded Map /
Empire II).

Known limitations: in the battle proper (not deployment) units can settle a few degrees off the ordered
facing after a rotate; group rotation turns around the selection's centre, not the grabbed unit.

## Controls (battle)

| Input | Effect |
|---|---|
| **Ctrl + right-drag** | Rotate the selected unit(s) in place. The facing follows the drag direction; the position and frontage stay the same. Several units turn as one block around the selection's centre. |
| **Ctrl + Alt + left-drag** (from empty ground) | The same rotate, on the left mouse button. |
| **Alt + left-drag on a unit** | Move it: the preview ("ghost") follows the pointer and the unit goes where you release. An unselected unit is selected first and moved alone; a selected unit moves together with the rest of the selection, keeping their formation. |
| **…then hold Ctrl** (during an Alt-drag) | The position freezes and the pointer is held in place; move the mouse left to turn counter-clockwise, right to turn clockwise. Release Ctrl to keep moving with the new facing. |
| **W A S D** | Keep moving the camera during all of these drags. |

A unit that is still marching keeps the formation you ordered (width, depth and facing) when you drag it, not the
one it happens to have on the way. A unit that is attacking or was pushed away from its line is taken as it stands.

Everything else, including plain Ctrl+left-click and Alt+left-drag on empty ground (box select), behaves as
in the unmodded game. In deployment, the game still refuses positions outside the deployment zone.

## Campaign: election crash fix

When a government loses an election and has no minister candidates left, the game crashes at the end of
the turn. That happens, for example, on turn 9 of the EETW Expanded Map Mod v2.2.e (Empire II 5.0), with
Ragusa. The mod lets the game create the missing candidates first, or keeps the government in office if
that's impossible. The same fix is also available on its own as
[EmpireElectionFix](https://github.com/drexack/EmpireElectionFix). Don't install both: they're both a
`dinput8.dll`.

## Campaign: slow turn fix

In long sessions, AI turns can get slower and slower, up to minutes in which the game looks frozen. The game
keeps short texts in one block of memory. When the block is nearly full, the game tidies it again for almost
every new text, instead of making it bigger. The mod doubles the block when it is still more than three quarters
full after tidying.

In a modded test campaign of 60 turns played by the AI, the same change cut the longest AI phase from 332 s to
133 s, and the average from 98 s to 88 s. AI turns that are slow for other reasons don't get faster. The game
still uses more memory the longer it runs, so restarting it now and then remains a good idea.

The same fix is also available on its own as [EmpireSlowTurnFix](https://github.com/drexack/EmpireSlowTurnFix).
Don't install both: they're both a `dinput8.dll`.

## Install

1. Build it (see *Building*) or take `dinput8.dll` from a release.
2. Copy `dinput8.dll` into the game folder, next to `Empire.exe`.
3. Start the game. `etw_unitcontrol.log` appears next to `Empire.exe` and lists which parts are active.

**Uninstall:** delete `dinput8.dll` from the game folder.

## What a proxy DLL is, and why you should be careful

Empire.exe loads the Windows library `dinput8.dll` (DirectInput) at start, and Windows looks in the game
folder first. A **proxy DLL** with that name in the game folder is loaded instead of the real one. It
forwards DirectInput to the real `dinput8.dll` in Windows and, running inside the game, changes the game's
code in memory. The game files on disk are never modified.

**A proxy DLL runs with all the rights of your Windows account.** A malicious one could read or delete
your files or install malware while the game still starts normally. Only use one from a source you trust,
compare the checksum published with a release, or read the source and build it yourself. Only one
`dinput8.dll` can be installed at a time.

## Compatibility

- Only for `Empire.exe` 1.5.0.0. Each part checks the exact game code it changes before patching it. On
  any other version, those parts stay off and the log says so.
- Works with Steam's original `Empire.exe`, which Windows can load at changing addresses, and with exes that a map mod has
  patched. Versions before 1.2 switched themselves off when the game wasn't loaded at `0x400000`.
- Works together with Empire Improvement Project (EIP, tested with 0.9.11-beta). EIP has the same election crash fix and
  skips its own when this one is there.
- Saves are not changed in format.

## Building

You need Visual Studio 2019/2022 or the Build Tools, with the C++ workload. Run:

```powershell
powershell -File build.ps1
```

This produces `build\dinput8.dll` and `dist\EmpireUnitControl.zip`.

## License

[MIT](LICENSE).

## Disclaimer

A fan-made mod, not affiliated with or endorsed by Creative Assembly or SEGA. *Empire: Total War* is a
trademark of its owners. Use at your own risk, and keep backups of your saves.
