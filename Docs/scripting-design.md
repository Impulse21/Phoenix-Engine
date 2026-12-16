# PHX Engine scripting (Luau) - design notes

Status: draft from design chats, 2026-12-09 to 2026-12-11. Nothing implemented yet. Items marked OPEN are not decided; ask Chris before choosing.

## Why
Chris wants fast iteration on gameplay without C++ compile times, and expects Claude to write most gameplay logic. A script boundary means a bad script produces an error message, not memory corruption in the engine. The engine and the API are Chris's; Claude works inside them.

## Decisions
- Language: Luau (embedded via its C API). Reasons: gradual types and `luau-analyze` give a static check on script code without launching the game; small, fast, MIT licensed.
- First use: game rules and flow, not per-entity behaviour. Spawning, weapon and pickup definitions, doors/objectives, win/lose, HUD values.
- Behaviour scripting is a later step, in two stages: (1) script picks a C++ behaviour and its parameters; (2) only if needed, a low-rate script callback for decisions. Never per-frame per-entity script.
- No script component. Script refers to entities by handle. A small tag component (name hash) lets C++ route events to script by name.
- Camera: C++ controller does the per-frame work; script sets mode and parameters.
- First prototype is set inside a building (no day/night cycle).
- Keep an app per game. Script replaces rules code, not the app. No generic "runner" executable that loads any game from script.

## Engine / app split
- The app (per game) owns: `main`, the `IApp` hooks, renderer setup, game-specific components, systems and C++ behaviours, and the game-specific script bindings (`give_weapon`, `open_door`, etc., which only mean something in that game).
- The engine owns the generic scripting layer: VM lifetime, loading scripts through the VFS, hot reload, firing events into script, error reporting with file and line, entity handle conversion and alive checks, and generic bindings (camera, CVars, debug draw). The app registers its game-specific functions on top.

## Layout and where files live
Scripts live with the game, in the game's content, mounted through the VFS (Mount array) at `/scripts`.

```
horde/
  src/             C++ app: components, bindings, behaviours
  scripts/         .luau gameplay, mounted at /scripts
    .luaurc        strict mode
    phx.d.luau     generated definitions (engine + game bindings), committed
    main.luau
    weapons.luau
```

- Development: load loose files from disk so hot reload works. Release: can go into the pak once pak mounting exists.
- Commit the generated definitions file so Claude Code can see the real API.
- No engine-level shared scripts for now. If a helper turns out to be shared by two games, move it then.
- OPEN: one global script for the whole run, or a script per level that loads and unloads with the level (e.g. `scripts/levels/`).

## Architecture
- One Luau VM, main thread only. Jobs never touch it.
- Game state lives in C++. Script reload = destroy the VM and load again. Rules state in script variables (wave number, score) is lost on reload; accepted for now. Could snapshot one designated table across reloads later, only if it hurts.
- Hand-written bindings on the Luau C API. No template binding library. Plain free functions in a namespace, C-style surface, no visitor patterns or base-class hierarchies.
- Definitions (prefabs, weapons) are Luau tables registered at load; C++ copies them into plain structs, so they cost nothing at runtime.
- Level markup (spawn points, triggers, rooms, doors) comes from Blender via glTF/JSON as named things; script refers to them by name. Layout stays with Chris, rules with script.
- Type definitions file for `luau-analyze` (`--definitions`, verify flag name) should be generated from, or kept next to, the binding registration so the two cannot drift.

## Entities and components (existing engine facts)
- Entity IDs are generational (`EntityId` built by `MakeEntityId(index, generation)`, packed into `value` with masks and offsets).
- Components declare `static constexpr u32 ID = WorldComponentId::X;`. A tag component is one new enum entry.
- Handle to script: `EntityId.value` as a Luau number if it is 32-bit (a double holds every u32). `type Entity = number` in the definitions; the checker cannot tell Entity from number, which is accepted.
- Every binding taking an Entity must check it is alive. Stale handle: no-op or nil, plus a warning with script file and line. Never crash.
- OPEN: is entity destruction deferred to end of frame? Events like `on_enemy_killed(e, by)` need `e` readable inside the callback. If destruction is immediate, pass position (and other needed data) in the event instead.

## Draft API (about 15 calls to start; add only when a script needs one)

```lua
-- script -> engine
spawn(prefab: string, pos: vec3): Entity
destroy(e: Entity)
find(tag: string): Entity?
spawn_points(group: string): {vec3}
position(e: Entity): vec3
damage(e: Entity, amount: number)       -- rules-level, not set_health
give_weapon(player: Entity, weapon: string)
open_door(tag: string)
set_hud(key: string, value: string)
end_game(won: boolean)

camera_follow(target: Entity, opts: {offset: vec3?, pitch: number?, fov: number?, smoothing: number?})
camera_look_at(pos: vec3, blend_time: number)
camera_release()
camera_shake(strength: number, duration: number)

-- engine -> script
on_start()
on_tick(dt: number)                      -- low rate
on_enemy_killed(e: Entity, by: Entity)
on_trigger_enter(tag: string, e: Entity)
on_pickup(item: string, by: Entity)
on_player_died()
```

Script mostly asks for rules-level changes (`damage`, `give_weapon`), not raw component writes.

## Proposed in chat, not yet confirmed by Chris
These were discussed and not objected to, but treat them as proposals.

- Game flow (menu, playing, won/lost, pause, restart) is driven from script: a plain `state` variable plus `load_level(name)`, `set_paused(p)`, `quit()`. C++ only knows which level is loaded and whether the game is paused.
- Level loading is request plus event: `load_level(name)` is async and returns immediately; engine calls `on_level_loaded(name)` when ready. Script never blocks on a load. Level teardown makes script-held handles stale, so scripts clear stored handles when a level ends.
- Pack mounting stays in C++ (manifest at startup). Script asks for levels by name and never sees mounts or packs. A `preload(name)` hint only if level streaming is added.
- ImGui: script gets its own per-frame `on_gui()` callback, called between NewFrame and render. Widgets return new values instead of taking pointers (`speed = gui.slider("Speed", speed, 0, 10)`). About 10 to 15 functions (window, text, button, slider, checkbox, same-line, separator, tree node). The binding layer counts open windows and closes them if the script errors, so ImGui's stack stays balanced (check whether the ImGui version has error recovery). Intended for debug/dev panels (spawn buttons, wave state); the player-facing HUD stays C++ via `set_hud`.
- Engine debug views (render stats, GPU timings, heaps, render graph, resource pools, jobs) stay in C++. Script reaches them only through `cvar_get(name)` / `cvar_set(name, value)`; each debug view is a CVar.
- Debug draw callable from script, rendered by C++: `debug_line(a, b, color)`, `debug_box(center, half_extents, color)`, `debug_sphere(center, radius, color)`. Possibly a read-only `stat(name)` later if needed.

## Camera notes
- Camera must update after player movement at the right point in the frame; script `on_tick` is low rate, so per-frame camera math stays in C++.
- Script does not touch the view array (view[0] = main camera, used by visibility). The wall cutout when the player is inside also stays in C++.
- Player-controlled zoom/rotate, if wanted, is input handling in C++; script would only set limits.

## Verification loop for Claude
- `luau-analyze` in strict mode against the generated definitions file.
- Headless mode (`engine::run`): run a scripted scenario with a fake player and log the results, to check behaviour as well as types. Game feel is Chris's to judge.

## Suggested order (not decided)
1. Write the first gameplay loop in C++ and see which parts keep getting tweaked; move those to script, so the API is shaped by real use.
2. For pure number tweaking, the existing CVar/config system may already be enough.

## OPEN questions
- Deferred vs immediate entity destruction (above).
- Global script vs per-level scripts (above).
- Whether enemy behaviour ever needs script callbacks, or the stage-1 parameter approach is enough.
- Hot reload trigger (file watch or a key/CVar).
- Input: how script queries actions (if at all), versus C++ handling all input.
