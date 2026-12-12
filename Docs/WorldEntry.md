# World entry and UI callbacks on Windows

The starting point is [the December follow-up](DecemberFollowup.md). The machine
uses UE 5.7 and the owner's enUS build 12340 data. Captures and realm logs
stay in the local workspace.

## Entry and exit

- A hidden pawn with collision disabled has not reached its spawn yet. For the
  local player, the minimap uses the server position until placement. It loads
  the tile under that position first, discards pending requests for the old
  view and rejects a cached indoor floor from a different map. A hidden rider
  with collision still enabled continues using the live actor. Leaving the
  world clears the render target. The upload budget remains one texture per tick.
- A power update changes the unit data even when the UI is still loading.
  FrameXML gets the current player values at entry. Later changes use the
  typed unit event. The generic opcode path used to emit an additional
  UNIT_MANA without a unit token, even before the player existed.
- The active pet token uses a charm before a summon. An unresolved reference
  no longer makes a destroyed unit look present. Death alone leaves the name
  available. The same GUID can reappear while the owner field stays set.
- Disconnect releases the current login attempt and loading-screen listeners.
  The persistent gameplay controller can still receive the new world position
  on the same connection manager. The editor checks a refusal and a retry
  through the packet parser. The live replay uses two separate client processes.
- The realm can send a module offer before the world authentication reply.
  Initialize each session before socket dispatch. The Windows client reports
  MODULE_FAILED because it cannot load the original module. It never runs
  downloaded code or returns fabricated check data. The server decides
  whether the connection is allowed. Malformed offers still produce diagnostics.

## FrameXML and macros

The stock pet bar refresh now also refreshes the tooltip of the visible
pet button that owns it. A cleared slot closes the tooltip even if the grid
keeps the button visible. An unrelated owner keeps its text.

A frame's HookScript retains the original XML or Lua script and runs added
callbacks in registration order. A saved GetScript result preserves its old
chain. The editor exercises 240 additional hooks, arguments containing nil,
return values and clearing the script.

Macro conditions consult the current modified-click bindings for named
actions like FOCUSCAST. The combat condition includes the active pet.
The macro icon and tooltip also react when a left modifier is released
while the matching right modifier stays down.
The offline pet test changes the unit flag on a real fixture entity while
the player stays idle and counts calls at the PetFollow boundary.

## Reproduction

Run the following from the project repository in the idle_wow workspace
after staging the Windows editor and installing the matching client.
Each output name must be fresh. MinimapWorldEntry needs graphics and the
local archives. It reads a terrain pixel outside the marker on first draw,
logout, re-entry and a switch between Azeroth and Kalimdor.

```powershell
$tests = 'Hud.MinimapWorldEntry','Hud.PetTooltips','Hud.PetUnitLifecycle',
    'Hud.UnitPowerLifecycle','Network.RealmModuleOffer','Network.WorldEntryRecovery',
    'Login.GameplayReentryAfterDisconnect','Hud.FrameHooks','Hud.MacroConditions'
./Scripts/Verification/Invoke-EditorChecks.ps1 -Name world-entry -Tests ($tests | ForEach-Object { "WowUnreal.$_" })
foreach ($id in 212,213,214,216,217,218) {
    $spec = Get-Item "./Scripts/Verification/$id-*.json"
    ./Scripts/Verification/Invoke-OfflineHudCapture.ps1 -Name "entry-$id" -Spec $spec.FullName
}
```

Use the [disposable realm fixture](InterfaceVerification.md) for routes 122
and 162. For 122, compare the second button immediately after the drop
with the first after the next login. The first map capture at re-entry
must already contain terrain. For 162, compare the original entrance,
the porch across the threshold and the return to the same indoor coordinates.
The early shots in offline 214 and 216 also test startup without moving
the player or inserting a delay.

## Results on December 12, 2026

All 44 selected editor tests passed on D3D12 without warnings or skips.
The installed client completed 32 steps and six packet checks in route 122
and 19 steps in route 162. All three raw client logs contained zero warnings
and zero errors. In the previous two-session 122 replay, each login produced
three early power warnings and one unknown module command, and each logout
produced seven stale name lookups.

The offline HUD tests on the previous build failed the stationary pet swap
and the callback-order assertion. The first map samples in 214, 216 and the
second login in 122 each had 2,032 black pixels out of 2,032 sampled. All
three had zero after the change. Sample every other pixel in each axis in
an annulus of radii 20 to 55 around (1171,106) at 1280 × 900. Treat RGB
values below 10 in all three channels as black. Exclude the marker and
border. Interior floor plans have intentional black areas outside the
building and are inspected separately.

Follow-ups include live controlled-unit replacement, entering the world again
in one client process after a complete disconnect, and checking the visible
pet portrait when the bar disappears before the entity.
