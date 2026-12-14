-------------------------- MODULE AlienLights --------------------------
\* Formal model of the alien-lights-ctl state machine.
\*
\* This is the specification the C helper is written against:
\*
\*   idle --Begin(cmd)--> pending --ApplyOk--> applied --SaveOk--> idle
\*                                  |                        |
\*                                  +--ApplyFail--> idle     +--SaveFail--> idle
\*
\* The controller cannot report its brightness, so `cache` is the only
\* source of truth for the UI. The model proves the two properties that
\* make that safe:
\*
\*   - the cache changes only after the controller acknowledged a command;
\*   - whenever the cache is trusted (idle, no error), it equals the
\*     brightness the controller was last given.
\*
\* A failed USB write may leave some segments at the old level. The helper
\* attempts a fail-dark write; the model lets that attempt either succeed
\* (hw = 0) or fail too (hw = UNKNOWN), and never pretends it knows more.
EXTENDS Integers, Naturals, TLC

CONSTANTS Brightnesses, MaxZones

ASSUME Brightnesses \subseteq 0..100
ASSUME 0 \in Brightnesses
ASSUME 100 \in Brightnesses

UNKNOWN == -1

VARIABLES
  hw,          \* hardware brightness, UNKNOWN when we cannot know it
  cache,       \* in-memory last commanded brightness (what the UI shows)
  disk,        \* persisted brightness, loaded on the next process start
  lastApplied, \* last brightness the controller acknowledged
  ui,          \* "idle" | "pending" | "applied"
  cmd,         \* in-flight command, "none" when idle
  target,      \* brightness the in-flight command asks for
  zones,       \* cached segment count, 0 when unknown
  lastNonZero, \* level a toggle restores after the lights were off
  error        \* the last apply or persistence step failed

vars == <<hw, cache, disk, lastApplied, ui, cmd, target, zones,
          lastNonZero, error>>

TypeOK ==
  /\ hw \in UNKNOWN..100
  /\ cache \in UNKNOWN..100
  /\ disk \in UNKNOWN..100
  /\ lastApplied \in UNKNOWN..100
  /\ ui \in {"idle", "pending", "applied"}
  /\ cmd \in {"none", "off", "on", "dim", "toggle"}
  /\ target \in 0..100
  /\ zones \in 0..MaxZones
  /\ lastNonZero \in 1..100
  /\ error \in BOOLEAN

Init ==
  /\ hw = UNKNOWN
  /\ disk \in {UNKNOWN, 0, 100} \cup Brightnesses
  /\ cache = disk
  /\ lastApplied = cache
  /\ ui = "idle"
  /\ cmd = "none"
  /\ target = 0
  /\ zones = 0
  /\ lastNonZero \in {1, 100} \cup (Brightnesses \ {0})
  /\ error = FALSE

\* The UI accepts one command at a time. Choosing a command never changes
\* the cache; it only arms the transition.
Begin(c, t) ==
  /\ ui = "idle"
  /\ error = FALSE
  /\ c \in {"off", "on", "dim", "toggle"}
  /\ t \in 0..100
  /\ ui' = "pending"
  /\ cmd' = c
  /\ target' = t
  /\ error' = FALSE
  /\ UNCHANGED <<hw, cache, disk, lastApplied, zones, lastNonZero>>

UserOff == Begin("off", 0)
UserOn == Begin("on", 100)
UserDim(p) ==
  /\ p \in Brightnesses
  /\ Begin("dim", p)

\* Toggle restores lastNonZero after off/unknown, otherwise turns off.
UserToggle ==
  Begin("toggle", IF cache \in {UNKNOWN, 0} THEN lastNonZero ELSE 0)

\* One all-or-nothing logical write. A failure may leave a partial write,
\* so the helper forgets the hardware state and remembers that it failed.
ApplyOk ==
  /\ ui = "pending"
  /\ hw' = target
  /\ ui' = "applied"
  /\ lastNonZero' = IF target > 0 THEN target ELSE lastNonZero
  /\ UNCHANGED <<cache, disk, lastApplied, cmd, target, zones, error>>

ApplyFail ==
  /\ ui = "pending"
  /\ hw' \in {0, UNKNOWN}
  /\ ui' = "idle"
  /\ cmd' = "none"
  /\ error' = TRUE
  /\ UNCHANGED <<cache, disk, lastApplied, target, zones, lastNonZero>>

\* The cache follows the controller, never the other way around.
SaveOk ==
  /\ ui = "applied"
  /\ cache' = target
  /\ disk' = target
  /\ lastApplied' = target
  /\ ui' = "idle"
  /\ cmd' = "none"
  /\ UNCHANGED <<hw, target, zones, lastNonZero, error>>

\* Hardware is at target, but the state file could not be written. The
\* in-memory cache moves forward (it is true right now); error tells the
\* next run not to trust the persisted copy.
SaveFail ==
  /\ ui = "applied"
  /\ cache' = target
  /\ lastApplied' = target
  /\ ui' = "idle"
  /\ cmd' = "none"
  /\ error' = TRUE
  /\ UNCHANGED <<hw, disk, target, zones, lastNonZero>>

\* A new process loads the state file and starts by knowing nothing about
\* the controller.
Restart ==
  /\ ui = "idle"
  /\ hw' = UNKNOWN
  /\ cache' = disk
  /\ lastApplied' = disk
  /\ ui' = "idle"
  /\ cmd' = "none"
  /\ error' = FALSE
  /\ UNCHANGED <<disk, target, zones, lastNonZero>>

\* Reading the configuration may change the segment count, never the light.
Refresh ==
  /\ ui = "idle"
  /\ zones' \in 0..MaxZones
  /\ UNCHANGED <<hw, cache, disk, lastApplied, ui, cmd, target,
                 lastNonZero, error>>

Next ==
  \/ UserOff
  \/ UserOn
  \/ \E p \in Brightnesses : UserDim(p)
  \/ UserToggle
  \/ ApplyOk
  \/ ApplyFail
  \/ SaveOk
  \/ SaveFail
  \/ Restart
  \/ Refresh

Spec == Init /\ [][Next]_vars

\* ---------------------------------------------------------------------
\* Properties
\* ---------------------------------------------------------------------

\* The cache is only ever the brightness of the last acknowledged command.
CacheIsLastApplied == cache = lastApplied

\* If no error is outstanding and we are not mid-command, the controller
\* is at the brightness the UI shows (unless it is unknown by definition).
TrustedHardwareMatchesCache ==
  (ui = "idle" /\ error = FALSE /\ hw # UNKNOWN) => hw = cache

\* A persistence failure is never silent: disk and cache may only differ
\* while error is set.
DiskMatchesCache == cache = disk \/ error

\* A pending command always names itself, so the UI can render "busy".
NoPendingWithoutCommand == (ui = "pending") => cmd # "none"

\* Toggle rules: from off/unknown it restores lastNonZero; from on/dim it
\* turns off.
ToggleFromOff ==
  (cmd = "toggle" /\ cache \in {UNKNOWN, 0}) => target = lastNonZero
ToggleFromOn ==
  (cmd = "toggle" /\ cache \notin {UNKNOWN, 0}) => target = 0

=============================================================================
