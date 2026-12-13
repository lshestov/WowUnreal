# Loading the world and building the HUD

December 13, 2026. Windows Development, enUS 12340, AzerothCore `4c60fb82dcf3`. Reproduction and sampling rules are in [RenderingChecks.md](RenderingChecks.md). All timings below are observations from this machine. Each of the two runs starts a new process. The system file cache is uncontrolled. The installed archive identities are recorded alongside each run. There were no simultaneous editor runs, builds or capture work during timing.

## Entry timing

Start at the engine process clock. The local input probe records the first frame after ProcessPlayerInput on which a locally possessed mover, spawn, collision, active mapping for W, movement callback and an available keyboard agree. The second sample requires walkable ground. It does not time the first server-confirmed displacement.

| Installed executable | Archives, ms | UI construction, ms | Initial terrain queue to release, ms | From world verification to input, s | From launch to input, s |
| --- | ---: | ---: | ---: | ---: | ---: |
| `3A480D2D3E0F` A | 3737 | 2352 | 8784 | 12.148 | 17.901 |
| `3A480D2D3E0F` B | 3735 | 2414 | 8311 | 11.663 | 17.295 |
| `6D9AED92E441` A | 15 | 2415 | 7815 | 11.230 | 13.311 |
| `6D9AED92E441` B | 15 | 2341 | 8380 | 11.683 | 13.662 |
| `1B5A3BD633B3` C | 16 | 2084 | 6999 | 9.967 | 11.940 |
| `1B5A3BD633B3` B | 15 | 2034 | 7468 | 10.430 | 12.412 |

The archive column measures the interval from the first archive-open log line to the completed manager. The UI column uses the start and success lines for loading the UI from MPQ. The measurements can overlap, so adding all columns double-counts work. Route 17 used the same generated input in all runs. Check all 25 terrain tiles, 286 Stormwind groups, the first grounded frame, the raw logs and fixture restoration alongside the time results.

## Archive lookup and building groups

The client only opens named files. StormLib was importing every name in each internal listfile even though lookup by path uses the hash table. `ba27f28` skips this import, preserving archive order, attributes and read-only access. A separate local comparison opened 18 archives both ways and compared 2,243 successful reads byte for byte (313,696,932 bytes). Eight additional entries from backup-enUS failed to read with either setting. The explicit listfile can still be opened by name. The Windows dependency smoke test and editor checks exercised the client wrapper.

In the baseline the last group of Stormwind landed 10 and 12 ms before the terrain gate opened. The tile below the player had loaded within 138 ms of queueing. `e06a92f` prepares consecutive groups in unused slots, initially prioritizing a first read for each building. It shares the four slots with terrain and reserves one from speculative use. Commit still follows GroupLoadOrder and the existing per-frame budget. Destruction and map transfer retire all outstanding reads. The full collision and terrain readiness checks remain in place.

On `6D9AED92E441`, Stormwind went from 4,745/4,463 ms between first and last group to 2,533/2,538 ms. Its 286 groups used 198/197 commit frames, peaking at three concurrent reads. The second run spent slightly longer between world verification and input than the second baseline. Most of the repeatable total gain comes from archive opening. Measure time before the first group as well as work on the groups themselves.

## First offline interval

`bafaf2a` records setup and frame boundaries in the existing CSV, game-thread work by frame and bookmarks for Unreal Insights. Older CSVs remain readable. The first interval still counts as an ordinary sample. It starts inside BeginPlay before engine initialization finishes, and the engine's thread counters can refer to an earlier frame.

| Route 17, offline | Ordinary p99, ms | First and worst interval, ms | Tile finalization p99, ms |
| --- | ---: | ---: | ---: |
| `3A480D2D3E0F` A / B | 5.830 / 5.766 | 150.654 / 149.498 | 18.696 / 18.554 |
| `6D9AED92E441` A / B | 5.809 / 5.728 | 223.341 / 179.762 | 19.623 / 18.164 |

On the second build setup accounted for 24.77/18.09 ms. The previous frame ended at 220.40/178.48 ms. Only 0.32/0.25 ms elapsed between the next game frame begin and its sample. The first interval increased in this comparison. The initial interval was the only ordinary sample above 50 ms on each run. Earlier builds also showed substantial variance. Keep the startup interval separate when investigating long frames during travel. The ten native profiling windows had largest individual p99 of 23.583/30.936 ms and maximum frame time of 40.909/33.312 ms. Those windows exclude login.

### Startup trace

A separate instrumented offline launch on `1B5A3BD633B3` recorded the initial Abbey step only. Export CPU timing events from Unreal Insights and intersect them with the interval starting at the first `WowPerformanceSetup` and ending `wallFrameMs` later. Timers are nested. The following durations on the game thread refer to the portions inside that interval.

| Timer | Start relative to setup, ms | Duration in the interval, ms |
| --- | ---: | ---: |
| FEngineLoop::Init | already running | 146.87 |
| WowPerformanceSetup | 0.00 | 19.50 |
| WaitForMovieToFinish | 19.58 | 96.94 |
| FViewport_Draw under the previous scope | 36.80 | 34.12 |
| FRigVMRegistry::RefreshEngineTypes | 116.80 | 30.02 |
| FEngineLoop::Tick | 146.88 | 26.97 |
| Slate_FlushFontCache inside that tick | 155.51 | 17.80 |

The frame CSV gives 174.257 ms from setup to sample, with 173.806 ms to the preceding frame end. The name of the loading-screen scope alone cannot establish that a video played. It also contains work such as drawing the viewport. The trace shows most time in engine initialization before the first tick. It supplies no reason to lower the tile budget. Treat this single instrumented run separately from the uninstrumented timing pairs.

## FrameXML layout

`616d882` replaces repeated linear searches by region identity with an index into current layout storage. An anchor may refer to a nameless object or to the previous owner of a reused name. Check those identities after reparenting and after storage grows. A vertical reset to zero has the same result for every nonnegative range, so skip the range walk on this path. Keep notifications on actual changes. Ten thousand lookups at the first and last of 2,048 widgets took 0.727 and 53.232 ms before indexing and 0.831 and 0.952 ms after. These are isolated samples. The native UI and world costs also vary between runs.

The two accepted final launches averaged 12.176 seconds to control, 5.422 seconds faster than the baseline mean. The intermediate pair averaged 13.487 seconds. Neither the timing nor the attribution is a guarantee for other hardware. The 100-step offline calendar and 67-step dynamic macro routes passed, including the calendar tooltip and switching the action tooltip when only pet combat changes.

One additional launch was excluded. Its temporary account closed, but the protected snapshot acquired a settings row for a separate, pre-existing account. The timestamp predated this run and the cause of the difference is unknown. The row was left intact. Both accepted repetitions used the new baseline and matched the protected state before and after the checks.
