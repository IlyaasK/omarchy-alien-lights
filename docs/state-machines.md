# State machines

The lighting system used to have its state spread across a shell click, a
Python process, a USB transfer and a cache file. This document pulls every
state into one place. The C helper (`src/state.c`), the QML widget
(`BarWidget.qml`) and the TLA+ model (`spec/AlienLights.tla`) all use the
tables below.

## 1. Lighting state (persisted)

The controller cannot report its current brightness, so the helper stores
the last state it successfully commanded.

| State     | `brightness` | Meaning                                  |
|-----------|--------------|------------------------------------------|
| `unknown` | -1           | no trustworthy cache (first run, corrupt file) |
| `off`     | 0            | all segments at zero                     |
| `dim`     | 1..99        | a non-zero level that is not full        |
| `on`      | 100          | full brightness                          |

`last_nonzero` is always 1..100 and remembers what a toggle should restore.
`zone_count` is 0 when unknown, otherwise 1..255. `platform_id` is a
16-bit controller identity.

### Command transitions

| Current            | `off` | `on` | `dim p`              | `toggle`                    |
|--------------------|-------|------|----------------------|-----------------------------|
| `unknown`          | off   | on   | off/dim/on by `p`    | on/dim at `last_nonzero`    |
| `off`              | off   | on   | off/dim/on by `p`    | on/dim at `last_nonzero`    |
| `dim x`            | off   | on   | off/dim/on by `p`    | off                         |
| `on`               | off   | on   | off/dim/on by `p`    | off                         |

`dim` collapses the boundaries: `dim 0` is `off`, `dim 100` is `on`.
`dim p` for 1..99 sets `last_nonzero = p` (and `on` sets it to 100).

```mermaid
stateDiagram-v2
    [*] --> unknown
    unknown --> off: off / dim 0
    unknown --> on: on / dim 100
    unknown --> dim: dim p / toggle
    off --> on: on / dim 100 / toggle
    off --> dim: dim p
    on --> off: off / dim 0 / toggle
    on --> dim: dim p
    dim --> off: off / dim 0 / toggle
    dim --> on: on / dim 100
    dim --> dim: dim p
```

## 2. Command pipeline (per process, one command)

Every invocation is one command. The process locks the state directory,
loads the cache, validates the transition, talks to USB, and only then
writes the cache.

```mermaid
stateDiagram-v2
    [*] --> idle
    idle --> pending: Begin(command)
    pending --> applied: ApplyOk (controller acknowledged)
    pending --> idle: ApplyFail (hardware darkened or unknown)
    applied --> idle: SaveOk (cache + disk updated)
    applied --> idle: SaveFail (cache updated, disk stale, error set)
    idle --> idle: Refresh (read-only; never changes light state)
    idle --> [*]: process exit
```

Rules the helper follows:

- Exactly one command runs at a time (`flock` on the state directory).
- The cache changes only after `ApplyOk`.
- `ApplyFail` never updates the cache and tries a fail-dark write.
- `SaveFail` keeps the new in-memory state, reports `persisted: false`, and
  the next process reloads the older disk state.
- `status`/`Refresh` never changes `off`/`dim`/`on`; it may only update the
  segment count, platform id and firmware.

## 3. UI state (QML)

| State      | Trigger                          | Bar behaviour                                  |
|------------|----------------------------------|------------------------------------------------|
| `unknown`  | no cache yet / bad helper output | lightbulb-on glyph, "state unknown" tooltip    |
| `off`      | helper reports `mode=off`        | lightbulb-off glyph, "lights are off" tooltip  |
| `on`/`dim` | helper reports a level           | lightbulb-on glyph, level in the tooltip       |
| `busy`     | a command is in flight           | widget dims to 55%, further clicks are ignored |
| `error`    | helper returned `ok:false`       | error text in the popup, last good state kept  |

The widget never invents a level: it renders `mode`/`brightness` from the
helper, and a failed command leaves the previous values untouched.

## 4. Model mapping

| TLA+ variable  | C / QML equivalent                                  |
|----------------|-----------------------------------------------------|
| `hw`           | actual controller brightness, -1 when unknown       |
| `cache`        | `light_state_t.brightness` in memory                |
| `disk`         | `~/.local/state/alien-lights/state`                 |
| `lastApplied` | last brightness the controller acknowledged         |
| `ui`           | `idle`/`pending`/`applied` process phase            |
| `cmd`          | `light_command_t`                                   |
| `target`       | brightness derived by `state_apply`                 |
| `zones`        | `light_state_t.zone_count`                          |
| `lastNonZero`  | `light_state_t.last_nonzero`                        |
| `error`        | failed apply or failed state write                  |

The TLA+ model checks that `cache = lastApplied` in every reachable state,
that trusted hardware matches the cache, and that a disk/cache divergence
is never silent (it is only reachable while `error` is set).
