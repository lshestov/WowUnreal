# FrameXML animations

The UI animation runtime supports Wrath's nonvisual `Animation` timers alongside
the existing `Alpha` and `Translation` animations. Omitting the Lua animation
type creates an `Animation`. Groups and child animations retain separate object
types and named/parent-key references.

XML comments are ignored at every animation level. Child `OnLoad` handlers run
after their properties and scripts are populated; the group `OnLoad` runs after
its children exist. This lets the original `AnimTimerFrame.xml` start its
15-second guild-roster delay without modifying Blizzard's FrameXML.

Group duration is available before playback and reflects changed child settings.
Orders run sequentially, with children of the same order running concurrently;
start and end delays contribute to the order duration. Pausing preserves elapsed
time. A child holds its final pose through its end delay. Its `OnFinished`
runs at the end of that interval, before the group finishes.
Callbacks that stop, pause or restart a group abort its old update immediately.

## Overlapping animations and long frames

The region owns the starting pose. Each playing group contributes its own
alpha and translation. Stopping one group removes just that contribution,
and stopping an idle group leaves later changes to the region intact.
A long frame can cross several orders or passes with the remaining time.
BOUNCE walks the orders backwards and exchanges the delays on the reverse
pass. As a guard against pathological add-on loops, an update processes
at most 60 seconds and 1,024 stage transitions. Durations up to 0.0001
seconds do not advance the group clock.

Verification scenarios 279–283 exercise the stock achievement toast, glyph
controls and calendar invitation, including two loop boundaries in one
update. The toast fixture loads the achievement module before constructing
its template, just as the stock event handler does. The calendar close
button clears the selected event and hides the panel. Its OnHide script
allows the flash timer to continue. The fixture stops it separately.

`WowUnreal.Hud.AnimationTimers` covers XML initialization, comment filtering,
object identity, delays, pause/resume, duration changes, ordering and reentrant
callbacks. `WowUnreal.Hud.TextureAnimations` covers the shared visual runtime.
Rendered verification also exercises the actual stock countdown before and
after `ReloadUI`.

The initial Windows check used a 20-step disposable-account route with three
visually inspected `FScreenshotRequest` captures. Both original
15-second countdowns complete. No animation creation, initialization or update
warnings remain in the rendered route.

Scale/rotation animations and complete compatibility with arbitrary addons
remain outside this verified subset.
