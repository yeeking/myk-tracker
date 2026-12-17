# MYK Tracker GL

MYK TRACKER is an integrated live performance and composition sequencer, sampler, synthesizer and effects system. 

It aims to capture the joy of rapidly editing and performing with sequences, with all sounds built-in. You can even save your songs in a MOD-like format and share them with other people. 

## Instructions

You can find most of the commands in the cheat sheet poster in the docs folder: 

https://github.com/yeeking/myk-tracker/blob/main/doc/MYK_Tracker_cheat_sheet.svg

The Focus-page addendum is alongside it:
[`MYK_Tracker_cheat_sheet_focus_addendum.svg`](doc/MYK_Tracker_cheat_sheet_focus_addendum.svg).

### Chord keys

Play a computer-piano key first to select a chord root. Plain `Q–P` retain the
original chord-family map: `MAJ`, `MIN`, `DOM`, `DIM`, `AUG`, `SUS`, `MAJX`,
`MINX`, `ALT`, and `QRTL`.

`Alt+Q–P` enter voice-led tone-network cycles. Release and press the same
shortcut again to advance that cycle. In an armed Sequence page or the Step
page, each entered Tonnetz chord writes to the current step like regular
chord entry and stays there. They stay audition-only on a disarmed Sequence
page and other performance pages.

| Key | Cycle |
| --- | --- |
| `Alt+Q` | `3PHX` Eulerian 3p hexacycle |
| `Alt+W` | `2PHX` Eulerian 2p hexacycle |
| `Alt+E` | `4POC` Eulerian octacycle |
| `Alt+R` | `2PDC` Eulerian decacycle |
| `Alt+T` | `ARCH` Archimedean hexacycle |
| `Alt+Y` | `TRST` Tristan hexacycle |
| `Alt+U` | `3PRV` reverse Eulerian 3p hexacycle |
| `Alt+I` | `2PRV` reverse Eulerian 2p hexacycle |
| `Alt+O` | `TR2P` alternate Tristan 2p hexacycle |
| `Alt+P` | `ARCR` reverse Archimedean hexacycle |

The tracker chooses compact, ascending inversions for the complete cycle,
minimizing voice movement and returning to the original voicing at the wrap.

## Developer Build

Clone the tracker repo, clone JUCE into `libs/JUCE`, then configure and build with CMake.

```bash
git clone <myk-tracker-repo-url>
cd myk-tracker
git clone https://github.com/juce-framework/JUCE.git libs/JUCE
cmake -B build .
cmake --build build --target myk-tracker-plug_Standalone
```

### FM UI visual prototype

`fm-synth-ui-prototype` is a separate OpenGL/JUCE design study for the FM
editor. It uses the production cube renderer and the `EVOLVE` patch values but
does not start audio, alter tracker state, or expose controls to MCP. Build it
with:

```bash
cmake --build build --target fm-synth-ui-prototype
```

It opens on `LANES`; press `1`, `2`, or `3` (or `Tab`) for `LANES`, `ROUTE`,
and `DEPTH`. Arrow keys choose an operator and its focused value; `Enter` or
Space simulates a held note; `+` and `-` adjust the shown index offset. Yellow
identifies the selected operator and cyan identifies the keyboard-editable
cell. Mouse drag pans and the wheel zooms only; neither edits data. For
repeatable screenshots, set `MYK_FM_UI_PROTOTYPE_CONCEPT` to `LANES`, `ROUTE`,
or `DEPTH` before launch.

### Performance benchmark

The opt-in offline benchmark measures callback and per-stage CPU time. Its
general scenes run at 44.1/48 kHz with 256-sample blocks; FM additionally runs
at 44.1/48/96 kHz with 64, 128, 256, and 512-sample blocks. It includes
isolated WAVE, DRUM, and FM scenes, their effect paths, plus CHOP idle,
capture, typical, four-stack, dense-MOD, and bounded eight-by-64-grain scenes.
It does not affect a normal build:

```bash
tools/run-performance-benchmark.sh performance-results/my-run
```

The standalone app is produced under:

```bash
build/myk-tracker-plug_artefacts/Debug/Standalone/
```

### VS Code debugging

Open the repository folder in VS Code, select `MYK Tracker GL (Debug
Standalone)` in the Run and Debug view, and press the green debug button (or
`F5`). The repository launch configuration configures the `build` directory as
a Debug build, builds the standalone target with two jobs, and launches it
under GDB. The Microsoft C/C++ extension is required for the `cppdbg` debugger.

## Project state compatibility

Tracker projects write the current schema version. Both lightweight
`STATE ONLY` XML files and portable `WITH AUDIO` ZIP/FLAC files contain the
same tracker document. Loading is deliberately permissive: a missing or
different version is treated as the current version-1 layout and MYK Tracker
attempts to restore the available fields. Malformed XML or JSON is still
rejected safely. There are no older-layout migration branches.

This permissive current-layout policy applies to project and plug-in state. It
is independent of the optional legacy MCP client handshake described below.

## Drum synth 808/909 presets

The DRUM machine has a `PSET` cell in the snare strip. `808` and `909` load
matched synthesized snare, hat, crash, and ride settings; `CUST` means one of
those timbral controls was edited afterwards. Presets leave kick/tom settings,
note responders, enable toggles, and gate mode untouched. The development-only
`drum-synth-render` target plus `tools/analyze_drum_renders.py` render and
compare the voices with local reference WAVs without making recordings part of
the tracker project or distribution.

The DRUM page is intentionally compact: every voice has `LEV`, Roland-style
controls, and one adventurous trigger-time control. Kick uses `TUNE`, `TONE`,
`DEC`, `PUNCH`, and the restored nine-shape `WAVE` selector; snare uses `TUNE`, `TONE`, `SNAP`, and `RING`; hats use
`TUNE`, `CDEC`, `ODEC`, and `METAL`; crash uses `TUNE`, `TONE`, `DEC`, and
`EDGE`; ride uses `TUNE`, `TONE`, `DEC`, and `BELL`; tom uses `TUNE`, `DEC`,
and `BEND`; clap uses `TONE`, `DEC`, `DENS`, and `ROOM`. Clap is a procedural
four-burst filtered-noise voice with a separate tail, using note 78 on fresh
machines (older projects leave it disabled to preserve silent formerly-unmapped
notes). `RING` now changes snare noise-tail duration only, leaving its tonal
shell unchanged. Adventure controls span `-10` to `+10`, preserve the selected
patch at zero, and alter several existing synthesis dimensions only when a
voice is triggered. Decay adjustments use geometric steps — 1% or 0.1% of the
octave range per press — for fast traversal; direct number entry remains exact. The compact grid regenerates DRUM MCP
control IDs, so direct-control clients must rediscover them. Active drum voices
briefly flash their name/enable header pair in the editor.

## Four-operator FM synth

`FM` is a polyphonic four-operator phase-modulation instrument based on the
ratio, modulation-index, complex-algorithm, feedback, and scaling techniques in
Chowning and Bristow's *FM Theory and Applications*. Add it from the machine
stack cycle after `DRUM`. `PSET` supplies thirteen practical and instructional
patches; `ALG` recalls `PAIR`, `CASC`, `PARM`, `2PAIR`, `SHARE`, `BRNCH`, `ADD`,
or `FDBK` routing while retaining the operator settings.

`EVOLVE` is a long-form feedback-cascade patch for held notes. Its three
modulators follow staggered multi-stage index envelopes over roughly 27
seconds, moving through bright, hollow, and rebuilt inharmonic phases while
the carrier remains audible. Velocity changes the depth of that evolution.

The production FM page is a compact four-lane editor: each `OP1`–`OP4` lane
keeps its envelope visible while exposing one keyboard-selected control bank.
Use Page Up/Page Down to cycle `CORE`, `ENV`, `SCALE`, `ROUTE`, and `GLOBAL`;
arrow keys retain the normal grid navigation, `[`/`]` move the focused value by
1% of its range and `{`/`}` (Shift) by 0.1%, and direct numeric entry remains
exact. The yellow header/envelope identifies
the selected operator, while the cyan cursor identifies the editable cell.
During playback, small amber cubes show older active voices and the newest
voice uses a larger red/orange cube at its real envelope stage/level. These
are explanatory runtime markers only: they do not alter sound or project
state. Page/bank/cursor state is likewise transient.

`CORE` contains operator enable, waveform, frequency mode, ratio/fixed pitch,
detune and output; `ENV` contains four rate/level pairs; `SCALE` contains
velocity, breakpoint and keyboard/rate scaling; `ROUTE` presents each lane's
four signed modulation indices (bracket steps are 1% / 0.1% of the ±16 range,
quantized to `0.01`) and output; `GLOBAL` contains preset,
algorithm, voices and global macros. The compact presentation deliberately
does not change the complete logical control grid used by MCP: direct
machine-control clients retain the existing FM control IDs and can continue to
discover and operate every parameter offscreen.

Each operator has a ratio (`RAT`) mode from `0.00–64.00`, a fixed-frequency
(`FIX`) mode from `0.1 Hz–20 kHz`, fine detune, output level, and a four-rate /
four-level envelope. `VEL`, `BP`, `LSL`, `LSR`, and `RSCL` make timbre and
envelope speed respond to performance and register. Matrix values are signed
modulation indices in radians (`-16.00…+16.00`), not percentages: increasing an
index adds significant sidebands, whereas changing an operator ratio changes
their spacing. Diagonal cells are feedback; cycles use a deterministic
one-sample delay.

The global `INDEX` and `FEED` controls scale off-diagonal and diagonal matrix
routes. `COLOR` morphs sine operators toward their chosen periodic/noise
waveform, and `DRIVE` adds efficient soft saturation. `VOI` selects one to eight
voices; mono legato preserves phase and envelopes while `GLIDE` moves between
pitches. Ratio operators follow notes, while fixed operators remain fixed for
formants and resonances. `MOD` exposes `FM PIT`, `FM IDX`, `FM FB`, and `FM COL`
only when an FM slot is installed. Factory patches use keyboard scaling to
limit unwanted high-register foldback, but extreme custom matrices may alias
deliberately. Machine-control clients should rediscover the new FM control IDs.

`drum-synth-render` accepts repeatable overrides such as
`--set hat.METAL=10`; `tools/analyze_drum_adventure.py` reports normalised
spectral, envelope, and onset changes for rendered adventure-control sweeps.
For hi-hat continuity investigations it also accepts `--repeat-ms 125 --count
256 --block-size 64`.  Analyse a WAV produced by the standalone master
recorder with `tools/analyze_hat_clicks.py --input <recording.wav> --output
performance-results/drum-synth/hat-clicks/<run> --interval-ms 125 --count
256`; it writes raw discontinuity/onset metrics plus waveform, aligned-onset,
and spectrogram plots.  The hat engine applies a 0.5 ms envelope recovery only
when an already-active hat is retriggered, and fades a closed hat into the
existing two-millisecond open-hat choke tail.  After a stopped transport clears
the voice, its six metal oscillators restart from a deterministic decorrelated
phase constellation.  A per-sample slew guard affects only coincident
multi-oscillator square-wave edges before the existing filters; ordinary edges
and active-retrigger phase/filter history remain unchanged.

## Sampler samplesets

The sampler machine's `LOAD SET` control imports a version-1 `DrumSampleSet`
XML document. Each `Sound` contributes its `midiNote`, and each child `Layer`
becomes one sampler row using its inclusive `velocityLow` and `velocityHigh`
range. Relative layer paths are resolved beside the XML first, then against
its optional `rootFolder`. Import decodes and validates the complete set in
the background and replaces the sampler only when every layer succeeds.

Sampleset layers use velocity to select the appropriate recording without a
second velocity-gain multiplier. Manually loaded samples keep the existing
velocity-gain behavior. `STATE ONLY` saves preserve layer paths and ranges;
`WITH AUDIO` additionally embeds every layer as portable FLAC audio.

Computer-key audition automatically changes with the current sequence's stack.
Without an enabled sampler it uses the normal lower-row chromatic piano map.
With an enabled sampler it uses the 22-key GM-drum map in the same order as
the sampleset XML `Sound` entries: `Z S X D C V G B H N J M Q W E R T Y U I O P`.
Each drum key emits its fixed GM note; `.` and `,` shift the entire GM row up
or down one octave so a pattern can be re-keyed into another octave. The shift
is clamped so every mapped key stays inside MIDI 1-127, and it never rewrites
the note under the cursor. A right-HUD badge shows the active entry octave for
both maps (e.g. `GM OCT +1` or `OCT 7`) while a key is being entered or the
octave is adjusted. On the Sequence page, piano-mode octave keys rewrite the
note under the cursor only while note entry is ARMed; the Step page keeps its
always-editable behaviour.

## Song page

Song rows present `SET`, `BEAT`, `BPM`, `EDIT`, `INS`, and `DEL`. Move to a
row's `INS` cell and press Enter to insert an independent copy directly below
it. The copy retains the source pattern, BPM, machine-enable state, and beat
count, while later Song rows move down. The existing `=` shortcut still
appends a clone of the currently viewed set. While Song playback is running,
the currently edited pattern follows the active Song row automatically; the
Song-page cursor stays where you put it and transport stop leaves the last
played pattern open. `EDIT` cannot browse away from the active pattern until
Song playback stops.

## Focus performance page

Press `Shift+F` while a machine value is selected to add or remove that
control from the Song-level Focus workspace, then press `8` to perform from
it. Focus has sixteen stable slots (`F01`–`F16`): its rows identify the stack,
machine, parameter and current value, and show that stack's final mono scope.
Only `VALUE` and `DEL` accept the cursor. Brackets, numeric entry, reset and
Enter use the original machine control's exact behaviour; Enter on `DEL` (or
`Shift+F`) removes the row. A green outline marks focused controls back on
their machine page. Focus entries persist with the song, rather than with an
individual pattern.

Focused parameters which declare a safe modulation binding appear as matching
`F01`–`F16` destinations in that stack's `MOD` page. These routes are
stack-local and temporary: modulation never changes the manually stored base
value. The current block-rate bindings cover DIST `DRV`, `TONE`, `MIX`, and
`OUT`; other focused controls remain direct performance controls and show
`--` until they have an explicit safe modulation mapping. CHOP's continuous
performance, grain, and macro controls provide audio-safe bindings; its
choices and momentary REC/PLAY/NEXT/TRG actions remain direct controls.

## CHOP granular transformation

`CHOP` is a reorderable mono serial effect placed after `CHSTR` in the slot
cycle. The home workflow is: arm `REC` to capture one to 32 quarter notes at a
`QNT` boundary, press `PLAY`, and the machine immediately loops exactly what
was recorded — one raw read of the whole bank at unity speed, no interpolation,
windowing, or seam smoothing (a mismatched loop point clicks by design). Any
control leaves the transparent home state and re-enables the granular engine:
`TAPE`, `STRCH`, or `CLOUD` modes, chop regions, grains, harmony and macros.
One press of `RESET` returns to the transparent loop: both completed banks and
`RLEN`/`QNT` are kept, every sound-shaping control returns to its home value,
`THRU` is switched off, grain activity is cleared, and the loop restarts at
sample zero. `RESET` with no completed bank restores the home values and
stays stopped; pressed during a capture it cancels that generation and plays
the previous bank.

`PLAY` and `RESET` act on the audio thread at the next callback — they never
wait for a clock tick. `PLAY` pressed while recording starts as soon as that
capture completes; `STOP` keeps the bounded release. `REC` remains quantised:
it arms until the next qualifying `QNT` boundary. The two 16-second banks let
a new generation record while the current one plays; captured audio is
transient and is deliberately cleared by project reset/load or sample-rate
changes.

`THRU` is an independent unity input monitor, not a mix level: recording
always listens to the input before `THRU`, captured playback is always unity,
and `THRU` only decides whether the live input is summed in as well. With
playback stopped and `THRU` off the slot outputs silence; use the stack's
SEND/RETURN gain for CHOP output level. A freshly inserted CHOP starts with
`THRU` on, so it stays transparent in the signal path.

The editor is one sectioned page: `CAPTURE / MONITOR` (`REC`, `RLEN`, `QNT`,
`THRU`, `PLAY`, `RESET`), `PLAYBACK` (`MODE`, `SPD`, `FINE`, `FRZ`, `RETRIG`),
`CHOP / COUNT` (`CHOP`, `SEL`, `STRT`, `END`, `POS`, `GCNT`, `NEXT`, `TRIG`)
and `GRAIN BEHAVIOUR` (density, length, pitch, envelope, macros, harmony and
seed). A persistent monitor rack on the right shows both physical capture
banks (`A` and `B`) at once: cyan min/max waveforms update during recording,
with chop divisions, the selected region, and playback/capture heads overlaid.
`REC`, `PLAY`, `OLD`, `READY`, and `EMPTY` show each bank's current role. The
eight `G1`–`G8` lamps are occupancy groups over CHOP's real 64-voice pool (each
lamp covers eight voice slots); their fill is the active count, not a separate
set of grain engines. Section headers, action cells, status cells and the
monitor rack are display-only and do not change cursor, Focus, saved state, or
MCP control IDs. The page keeps every control visible at 1280x1024 and low
resolutions while the fixed logical MCP grid continues to expose every control.
CHOP observes tonal notes actually dispatched to its own stack. `FOLLOW`,
`MATCH`, and `TRANS` use those recorded/current pitch-class masks; drum-origin
notes are excluded. V1 uses cubic interpolation in the granular engine, so
high playback increments can alias. The default relative grain length is 1.25
hops, giving STRCH/CLOUD enough overlap to sound continuous; reduce `LEN` for
gaps. Use the existing `tracker_machine_control` tool with the slot's stable
ID; `REC`, `PLAY`, `FRZ`, and `THRU` also accept idempotent numeric 0/1
inserts. `RESET` is a visual performance action and has no MCP tool of its
own.

## GRANDAD rhythmic granular looper

`GRANDAD` is a separate serial effect immediately after `CHOP` in the machine
cycle. `REC` and `PLAY` queue to the next four-beat bar boundary. `CAPLEN`
records one to sixteen bars into a fixed 32-second mono buffer, and `PLAYLEN`
selects up to the completed phrase length; a full 16-bar recording therefore
requires 120 BPM or faster. `MODE=REPL` replaces samples while recording and
`MODE=ODUB` adds dry input at unity. GRANDAD never records its own wet output.

At `GCNT=1`, `GLEN=100%`, zero pitch range, and `RSTART=0`, GRANDAD emits one
cohesive, bar-locked phrase grain. Higher `GCNT` divides it into timed sections.
`GLEN` is a gate only: reducing it ends a section early while retaining its
normal source speed and pitch. `PLO`/`PHI` alone select a deterministic random
pitch range without moving the trigger grid, and `RSTART` picks another equal
rhythmic section at the requested probability. Once PLAY has been requested,
GRANDAD resumes on a bar boundary when tracker transport restarts or its stack
slot is re-enabled; STOP clears that playback intent. `THRU` is an independent
unity dry monitor and defaults on. The right panel exposes the waveform,
capture/play heads, bar grid, active voice count and selected source section. Use the ordinary
`tracker_machine_control` MCP operation with aliases `grandad` or `gdad`; audio
and telemetry are transient.

## LANG minimal machine example

`LANG` (`myklang`/`lang` through the generic machine-control API) is a silent,
stack-selectable reference machine. Its `AMT` (0–1) and `ON` controls are
editable through the grid and MCP and survive normal machine-state save/load.
They intentionally do not affect audio or notes; the class demonstrates the
smallest safe UI/state implementation before DSP is added.

## Network MCP and OSC control

The standalone application starts an MCP Streamable HTTP server on loopback at
`http://127.0.0.1:8080/mcp`. Set `MYK_TRACKER_MCP_PORT` before launch to use
another port. Remote access is opt-in: set `MYK_TRACKER_MCP_BIND_ADDRESS` to a
specific LAN address or `0.0.0.0`. The server implements MCP `2026-07-28` and
provides neither TLS nor authentication, so expose it only on a trusted LAN.

Tracker receives OSC control on UDP port `9001` from local or remote hosts.
It sends hardware/LCD cell updates to `127.0.0.1:9000` by default; set
`MYK_TRACKER_OSC_DISPLAY_HOST` and optionally `MYK_TRACKER_OSC_DISPLAY_PORT`
to direct that output to another machine.

The same `/mcp` endpoint also accepts the tool-focused legacy handshake used
by LM Studio and similar clients: `initialize`, `notifications/initialized`,
`tools/list`, and `tools/call`. It negotiates `2024-11-05`, `2025-03-26`,
`2025-06-18`, or `2025-11-25` and routes every tool through the same tracker
control service. No token or OAuth configuration is needed; resources remain
a modern-MCP feature.

Useful resources include `myktracker://state`, `myktracker://view`,
`myktracker://song`, and `myktracker://capabilities`. The server exposes tools
for transport, steps, sequences, song rows, machine stacks, machine cells,
local sample loading, GUI-equivalent actions, UI screenshots, and confirmed
application actions. `tracker_application` requires `confirm: true` for reset
and quit. Sample loads return a `loadId`; call `tracker_load_sample` with
`action: "status"` to poll.

`tracker_screenshot` captures the active tracker editor as a PNG MCP image
content block for vision models. It requires a visible standalone editor and
returns `ui_unavailable` when no editor is active. The base64 PNG is in
`content[0].data`; `structuredContent` reports `width`, `height`, and `bytes`
without duplicating the image payload.

Every RPC request needs the modern MCP headers and a per-request protocol
envelope in `params._meta`. For example:

```bash
curl -X POST http://127.0.0.1:8080/mcp \
  -H 'Content-Type: application/json' \
  -H 'Mcp-Protocol-Version: 2026-07-28' \
  -H 'Mcp-Method: tools/call' \
  -H 'Mcp-Name: tracker_get_state' \
  --data '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"tracker_get_state","arguments":{"scope":"view"},"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28"}}}'
```

Mutating tools can include `expectedContentRevision` and
`expectedViewRevision` from a prior response. State-changing musical edits
advance the former; navigation advances the latter. The endpoint accepts
requests on the configured IPv4 bind address.

`tracker_machine_control` supports direct, GUI-independent addressing. Query
`tracker_get_state` with `{"scope":"machine_controls"}` to obtain every
stack/slot control and its stable ID, then call the tool with `stackId`, the
persisted `slotId`, and either the control suffix or full address. For example,
an envelope attack adjustment can be made without moving the visible cursor:

```json
{"stackId":0,"slotId":"slot-1","controlId":"a-5-1","action":"adjust","direction":1,"fine":false}
```

`direction` is a +/-1 sign: ranged controls move 1% of their range per call,
or 0.1% with `"fine":true`; discrete controls (toggles, cycles) use the sign
only. The full equivalent control ID is
`stack/0/slot/slot-1/control/a-5-1`. Direct machine calls do not change the
current GUI page or cursor, so they are safe while a person is navigating the
tracker. The older `row`/`column` form remains only for compatibility and is
cursor-driven.

Focus is an action on that same direct-control API; there is no separate Focus
tool. After rediscovering `slotId` and `controlId` from
`tracker_get_state` with `scope:"machine_controls"`, add or remove a control:

```json
{"stackId":0,"slotId":"slot-1","controlId":"a-5-1","action":"focus"}
```

```json
{"stackId":0,"slotId":"slot-1","controlId":"a-5-1","action":"unfocus"}
```

Use `"toggle_focus"` when a client intentionally wants toggle semantics. The
discovery metadata reports `focusable:false` for unavailable controls,
including the fixed `mod-matrix` pseudo-slot. Focus addresses use persisted
slot identities rather than visible grid coordinates, so they remain stable
while somebody navigates the editor.

`tracker_edit_machine_stack` supports idempotent `set_muted` and `set_solo`
actions as well as `action: "set_send"`; provide the
numeric stack and slot indexes plus `gainDb`. Set `gainDb` to `-60` to mute an
aux send without altering the selected UI cell.

For agent-safe machine bypass, use `action: "set_enabled"` with `stackId`,
`slotId`, and `enabled: true` or `enabled: false`. This is idempotent; unlike
the older `toggle` action, retrying it cannot accidentally reverse the state.

### Compact sequence tools

For LLM-friendly pattern editing, use the compact tools rather than reading
the complete state document. `tracker_notes` returns sparse note rows as
`n: [[stepId, note, ...], ...]`; `tracker_step` returns raw event rows as
`v: [[command, note, velocity, durationTicks], ...]`.

`tracker_edit_sequence` accepts `controlMode` plus `headCount`, `headIndex`,
`ticksPerStep`, `mode` (`linear`, `random`, or `rand_chord`), `polyphony`, `octaves` (1–4),
`rhythm`, and `headProbability`. Rhythm is any nonzero binary pattern of one
to four bits. Head configuration and live positions are included in state and
sequence-set resources. Probability gates a whole step/chord; events no longer
carry their own probability field.

`tracker_set_step` accepts note-mode and control-mode commands, including
`toggle_aux_1`, `toggle_aux_2`, and `filter_cutoff` (aliases `taux1`, `taux2`,
and `coff`). A `filter_cutoff` event stores its cutoff in the note field;
supply `note` or `cutoffHz` in the range `20`–`20000` Hz. `tracker_ui_action`
also supports `action: "control_mode"` to toggle the current sequence between
note and control entry. Use `action: "focus_sequence"` with `setId`,
`sequenceId`, and optional `stepId` to return to a sequence cursor without
changing its data.

`tracker_notes_set` queues an atomic, offscreen track replacement for the next
audio block. It does not change the visible page or cursor. Its compact `notes` array
is step-ordered: a number is one note, an inner array is a chord, and `0` or
`null` is a rest. Its optional matching `velocities` array preserves per-note
MIDI velocities: use a number for a single note and an equally sized array for
a chord (rest entries are ignored). Without it, `velocity` and `durationTicks`
apply to every supplied note.
If the list is longer than the current track, the track grows to fit it, up to
128 steps; longer lists are rejected without changing the pattern. Supply an
optional `length` (at least `notes.length`, 1–128) to set the final track
length, including shrinking an existing track.
`tracker_notes_set`, `tracker_lengths_set`, `tracker_set_step`, and
`tracker_edit_sequence` address their `setId`/`sequenceId` data directly and
never move the visible cursor or change the editor page. Use the explicit
`tracker_ui_action` `focus_sequence` action only when an MCP client wants to
navigate the tracker UI.
For exact event replacement, supply `steps` instead of `notes`; it must contain
exactly `length` objects in the form
`{"active":true,"rows":[[command,note,velocity,durationTicks],...]}`. The two
forms are mutually exclusive and replacements remain limited to 128 steps.
The response includes `status:"queued"`, `updateId`, and whether it superseded
an unapplied replacement. Call the same tool with `action:"status"` to retrieve
the latest accepted and applied IDs for a sequence.

Validation, normalization, allocation, and display preparation run on the
message thread. The callback performs one preallocated step-bank swap at its
next block boundary and returns old storage for message-thread destruction;
there is no per-step callback locking, allocation, or GUI rebuild. This makes
the tool suitable for background variation polling without moving the cursor
or stalling audio.
`tracker_lengths_set` takes one duration per track step and updates every note
in that step (the example below assumes a four-step track). For example:

```json
{"setId":0,"sequenceId":0,"notes":[60,[64,67],0,72],"velocity":96,"durationTicks":2}
```

```json
{"setId":0,"sequenceId":0,"lengths":[1,2,1,4]}
```

The `/health` endpoint is available for local diagnostics. If port binding
fails, the tracker continues running without MCP control.
