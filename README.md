# SliceLab

An MPC-style sample chopper instrument (VST3 / AU) for Ableton Live. Load one sample, chop it
into up to 128 slices across 8 pad banks, and play the slices from MIDI: slice 1 is note C1
(36), slice 2 is C#1, and so on.

## Using it in Live

1. Rescan plugins (Settings > Plug-Ins > Rescan), then drag **SliceLab** onto a MIDI track.
2. A new SliceLab opens on the Edit page's **SAMPLE** tab: click **Import** (or **Library** for a program you already have),
   drag a sample onto the plugin (from Splice, Finder or Live's browser, or a clip from a Live track), or click the **SAMPLE** box.
3. On the **CHOP** tab, pick a mode. The sample re-chops as soon as you change a setting, as on the MPC:
   - **Manual**: click the waveform to add slice points.
   - **Threshold**: transient detection, with Sensitivity and Min length.
   - **Regions**: N equal slices.
   - **BPM**: a beat grid. **Detect** guesses the tempo, assuming the sample is whole bars of 4/4.
4. Play pads with MIDI (pad A01 = C1, A02 = C#1 ...) or click them (higher on a pad = louder).

### Skins
The **SKIN** box at the left of the toolbar changes the look of the whole plugin: the arrows step
through the skins, and clicking the name shows the list. There are seven: Studio Dark (the original
look), Ivory Hardware, Phosphor, Neon Night, Walnut & Amber, Graph Paper and Arctic. Every open
SliceLab window changes at once, and the choice is remembered for next time (in
`~/Library/Application Support/SliceLab/SliceLab.settings`), not saved with the Live set.

### The screen
- **Layout**: the pads are in a column at the right, with the sample screen to their left and its
  controls under the waveform. The Bass, Drums, Sequencer and Grid pages use the whole window.
- **Number fields** (START, END, CUE, TUNE ...): click to select, drag up or down or scroll to change,
  hold Shift for fine steps, double-click to type a value. Fields with a down arrow open a list.
- **Waveform**: click to set the CUE point and play that slice. Drag a green slice line to move it
  (LINK SLICES keeps shared points together; hold Alt to split them, Cmd to skip zero-snap).
  Double-click to split, shift-drag to select a range, right-click for more, scroll to zoom.
  The strip under the waveform shows the whole sample: drag it to scroll.
- **Bottom bar**: CHOP / PAD / PROCESS tabs, ZOOM - +, PLAY (hold to hear the selected slice),
  SLICE+ (split at the cue point).

### Key, tempo and pitch (the strip under the waveform)
- **KEY / BPM** (left): the original sample's key and tempo. SliceLab reads them from the file name
  when it has them (Splice and most packs: `RNB_88_vocal_Cm.wav`), otherwise detects them from the audio.
  It shows "-" when there's nothing to find (no key in a drum loop, no tempo in a one-shot).
  If a value is wrong, pick the key from its list or double-click BPM and type it.
- **PITCH dial**: 12 o'clock is the original pitch. Turn right to go up and left to go down, in semitones,
  up to 4 octaves (48 st) each way.
- **TEMPO dial**: 12 o'clock is the original BPM. Turn left to slow down to 10% of it and right to speed up to
  200% (for a 100 BPM sample: 10 to 200 BPM), in 1 BPM steps.
- Dials: drag up/down or scroll; hold Shift for fine control; double-click to go back to 12 o'clock.
- **PRESERVE KEY** on: the key stays the same at any tempo. Off: faster plays higher, slower plays lower, like a record.
- **PLAYS IN / NEW BPM** (right): the key and tempo you're hearing now. **RESET** goes back to the original.

This doesn't change your sample: you still edit the original, and SliceLab plays a processed copy
(updated in the background; NEW BPM says UPDATING meanwhile). Slices stay where they are and play
longer or shorter with the tempo. SLICE TO NEW TRACK copies what you hear, at the new pitch and tempo.
Extreme settings (several octaves down, for example) sound grainy, as they do in other samplers.

### TRIM tab (one slice, with a loop)
Like the MPC's Trim mode. The waveform zooms to the selected slice and dims the rest.
- **Slice / Start / End**: pick a slice and fine-tune its edges.
- **Loop**: Off, Forward, Reverse (plays to the end, then loops backwards) or Alternating (back and forth).
  A loop runs between the **loop point** (the yellow **L** on the waveform, drag it) and the slice end,
  and plays while the key is held, so turning a loop on sets the slice to Note on.
- **X-fade** blends the loop seam (up to 500 ms), with a **Linear** or **Equal power** curve.

### PAD tab (per slice)
Three small pages, so only a few fields show at once:
- **Sound**: Tune, Fine, Level, Pan, Velocity (how much key velocity changes the level) and Mute group
  (slices in the same group cut each other off).
- **Envelope**: Attack, Hold, Decay, Sustain and Release (Fade out for One shot slices).
  With Sustain at 100 % (the default) there's no decay stage, as before.
- **Filter**: Off, Low pass, High pass or Band pass, with Cutoff and Resonance.

Always on the tab: Reverse, One shot / Note on, and Snap 0X (move the slice ends to zero crossings).

### PROCESS tab (destructive, undoable)
Choose **Range** to process a section you Shift-drag on the waveform, **Slice** to process the selected
chop, or **Whole** to process the current sample from start to finish. These targets apply to tools
such as Reverse, Fade in/out, Silence, and Discard.
- **Normalize** always adjusts the whole sample using a single gain change.
- **Crop** trims the whole sample. Drag the gold **In** and **Out** markers, or double-click
  either time field to type a position in seconds. **Apply crop** keeps the audio and chops
  between the markers.
- **Tool** list, set its values, then **Apply**: Time stretch (25-400 %, keeping pitch), Pitch shift
  (+-24 st, with or without keeping the length), Gain change (+-18 dB), Bit reduce (1-16 bits),
  Flip to mono (left, right or both mixed, as a new mono program; the stereo original stays as it is), Fade shape (Linear, Log, Exp, Sqrt, Square, Sine),
  **Copy to new program** (the target becomes a new program, this one isn't changed) and
  **Slices to programs** (every slice becomes its own program, keeping its pad settings).

Slice points follow every edit. **Undo** and **Redo** share one history across SliceLab pages,
including sample and pad edits, programs, tracks, patterns, Grid edits, and sound controls.
On every page, they sit at the right end of the banner directly below the navigation.
Next to them are the master transport buttons: green **Play** plays the Grid arrangement as arranged (an empty Grid
plays nothing), except on the **Drums** and **Bass** pages, where it loops that page's own pattern, so you can start
a song there and hear the beat or bass line as you build it. **Stop** stops whatever is playing, and red **Rec**
records a new pattern for the page that's open (on Drums: the pads, onto the steps as it loops).
A short note beside them says what Play and Rec will do on this page.
**Erase** (as on an MPC; no button yet: SliceBox's control panel holds it with Shift + Tap Tempo, through
`setErase`): while it's held and a pattern plays, each pad or key you hold clears its own steps as the
playhead passes them. Pads still sound and nothing is recorded; one hold is one Undo.
A drag is one edit. Use the buttons or Cmd+Z and Cmd+Shift+Z (up to 16 edits per instance).
Preview, navigation, and writes to files do not create history entries.

## Standalone app (without Live)

SliceLab also runs as its own app: **SliceLab** in Applications. Everything works as in Live, with these differences:
- **Options** (top left of the window) > **Audio/MIDI Settings**: pick your audio interface, its output, and your MIDI keyboard.
- **Master** (the knob top right, its level beside it) sets the output level, from **Off** (fully left) up to
  **0 dB** (no boost, so it can't push the mix into your interface). Drag it up or down, or scroll; double-click
  goes back to -12 dB. It starts at **-12 dB** every time, so the first hit isn't full level in your headphones, and
  a gentle limiter keeps a loud mix just under full scale (-1 dB). **LIMIT** under the level switches it on (orange)
  or off (grey), to compare the limited and unlimited output; it fills in while it's limiting. It's on every time
  SliceLab starts, and the switch is undoable. The limiter is on what you hear only: stems, exports and resampling
  are left as they are.
- **Tempo** (next to Master, only in the app) sets the tempo for the sequencer, the Grid song and the bass.
  It's saved with your work. The Play buttons on the Drums, Sequencer and Grid pages run SliceLab's own transport.
- The Sample tab's **Input** lists your interface's inputs: stereo pairs (*In 1+2*, *In 3+4* ...), then each input
  on its own (*In 1* ... records mono), then *SliceLab output*. The list follows the interface you pick.
- The first time, the app mutes its audio input to avoid feedback: untick **Mute audio input** in Audio/MIDI Settings
  to record. macOS also asks once for permission to use the inputs.

## The SAMPLE tab: Import, Library, recording
The Edit page's first tab, **SAMPLE**, is where a sample gets in. The other tabs (Chop, Trim, Pad, Process) then work on it.
- **IMPORT** (first, at the left): pick one or more samples; each becomes a program in the library, and the
  first opens on the **CHOP** tab.
- **LIBRARY**: the programs you already have, over the waveform on the Chop tab.

To the right, recording, like the MPC's Sampler (it was the Sampler page before):
- **Input**: *Sidechain* records what Live sends to SliceLab's sidechain input: on SliceLab's device in Live's
  device view, use the **Sidechain** menu (it says *No Input* at first) to pick a track, or Ext. In for your audio interface.
  *SliceLab output* resamples what you play on the pads.
- **Channels** Stereo or Mono, **Max length** (up to 5 minutes), **Threshold** (or drag the orange marker on the meter).
- **ARM** waits for sound over the threshold, then records. **RECORD** starts straight away. **STOP** ends the take.
- **Method**: *Sample*: drop slice marks with **ADD SLICE**. *Slice*: pads and keys drop slice marks too
  (they don't play while recording).
- **KEEP AS NEW PROGRAM** adds the take to your library, chopped at your slice marks, and opens it on the Chop tab.
  **DISCARD** throws it away.

### Pads
Banks A-H hold 16 slices each (128 total). Pad lights: yellow = has a slice, green = selected,
red = no sample assigned. A pad flashes white when it's hit.

Bank buttons: green = the bank shown in the center, white dot = the bank has samples,
blue = a key just played a pad in that bank while another bank is shown. Only clicking a bank
button changes which bank is shown, and the plugin always opens on bank A.

**PADS CUT** (under the bank buttons) decides what a new hit stops, so you can hear the chops the way a track
will play them. *Any pad* (the default): each hit stops whatever was playing, one chop at a time. *Same pad*:
hitting a pad again stops its own last hit. *Off*: hits overlap. Each program keeps its own setting, and
**SLICE TO NEW TRACK** gives the new track the same one (change it there on the Tracks page).

### Playing the pads from a MIDI keyboard
Nothing to map: keys count up from the **low key** (C1 by default) across every bank.
Keys 1-16 play bank A, key 17 plays bank B pad 1, key 33 plays bank C pad 1, and so on.
If your keyboard's lowest key isn't C1 (25-key keyboards often start at C2), press **LEARN**
in the KEYBOARD section, then press your lowest key once. You can also drag, scroll or type
the LOW KEY field (a note name like `C2` or a number). The low key is saved with the Live set and
also applies to tracks. In Live, the plugin hears your keyboard when its track is armed
(selecting a MIDI track arms it by default).

With the SliceLab window focused on **Edit** or **Tracks**, type
`A W S E D F T G Y H U J K O L P` to play pads 1–16 of the visible bank. **P** plays A16 in bank A,
B16 in bank B, and so on. On Tracks the keys play the selected track. These typing shortcuts follow
the visible bank independently of Live's octave setting; incoming MIDI still follows **LOW KEY**.

The edited audio and all slices are saved inside the Live set, so the original file isn't needed.

### Dig and load to pads

**Dig** sits just before **Edit** in SliceLab's top bar. It opens Crate-Digger's Home screen
the first time you use it in that window. Open a sound, adjust the trim if needed, then click
**Send to Edit** inside the expanded result. Each send adds a program to the sample library,
detects transients, and opens the assigned pads on **Edit**.
Use **Edit → Library** to revisit earlier sends. Saving the Live Set includes all the programs, and
**Save library** lets you reopen them in another Set. Returning to **Dig** restores your search or
crate. A fresh SliceLab instance still opens on **Edit** (its Sample tab).

Dig searches three free archives: **Citizen DJ** (Library of Congress), **NASA** and
**Wikimedia Commons**. It only shows sounds you can use in a released track: non-commercial,
unclear and ShareAlike results are always hidden. Each send carries the credit line the archive
asks for; see it under **Source Credit**.

Dig is built into SliceLab: nothing else needs to be installed. SliceLab serves Crate-Digger's
page itself (from `external/crate-digger`) and adds two small scripts of its own
(`Source/Dig/`). Stem separation, Community packs and export to a folder stay in the
Crate-Digger app and plugin.

### From Crate-Digger

In Crate-Digger, click **Open in SliceLab** on a trimmed selection or one separated stem.
On SliceLab's **Edit** page, choose **Crate-Digger → Receive Sample**. You can also do this first
to wait for a send in that instance. SliceLab opens the audio in a separate program when
you're already working on a sample. The BPM and key estimates are used when available.
Use the same menu for **Original Tempo** or **Project Tempo**, then hold **Play** to audition.
**Chop to Pads** finds transients and maps the resulting slices in order. **Source Credit** shows
the transferred attribution, which is saved with the program.


## Bass (mono bass synth)
The **BASS** page is a mono bass synth modelled on the MPC's Bassline plugin. It fills the whole window: there are
no pads on screen, but your controller's pads play it.
- **Playing it**: while the Bass page is open, every MIDI channel that no track uses plays the bass. Pads play the
  16 notes of the **PAD BANK** chosen at the bottom (bank A: the first pad is C1, bank B starts at E2 and so on; the
  bank is shared with the sample pages). The bass also always listens on its own **Bass MIDI ch** (16 by default,
  top right), on any page, so a separate MIDI track in Live set to that channel can play it while the pads play samples
  (if a SliceLab track uses the same channel, the track plays instead).
- **Writing bass lines: the pattern bar.** The bar in the row with the top Play, Stop and Rec (with its own **Play**)
  shows the bass pattern you're on: a real pattern, the same one the Seq and Grid pages show, so there's nothing to
  save. The top **Rec** records a **new** bass pattern as it loops (after a count-in from a stop); the one you were
  on stays as it is. **Overdub** (beside the bar's Play, or **Shift+Rec**) records on top of the pattern you're on
  instead, straight away if it's playing. Rec or Overdub again stops, and one Undo takes the recording back (after
  Rec, to the pattern you were on). Notes you click in go in at once too. The **arrows** step through the bass
  patterns; **Start new pattern** in the bar's menu gives an empty one without recording. The menu also opens another bass pattern, **Duplicates** this one
  as a new pattern (for a variation) and **Clears** this pattern's steps. Deleting a pattern (the bar's menu, here or on the Seq page)
  empties it. While the Grid plays, the pattern plays in place of the Grid's Bass row.
- **A longer bass line**: its step row's **17-32 / 33-48 / 49-64** buttons show and hide pages as on the Drums
  page, and one past the end of the pattern lengthens it to that page (a 16-step line, **33-48**: 48 steps), its notes
  kept; one Undo takes it back. The length field beside them sets any length, up to 256 steps.
- **Octave** (Performance section) moves everything you play down or up, up to 4 octaves each way, and
  the "Pads play" range at the bottom follows it. Live's computer keyboard starts at C3 (the A key):
  set Octave to -2 to play it down at C1. Presets don't change it.
- One note at a time: the newest key wins, and letting go goes back to a key still held. **Glide time** slides between
  notes; **Retrig** off lets overlapping notes slide without restarting the envelopes. Pitch bend uses **Bend range**.
- **Oscillator**: drag the name bar to morph Saw octave, Saw, Square and Sine; **Start phase** Free / 0° / 180°;
  **Sub-octave**, **Fifth**, and **Boost** (a peak that follows the note, at **Boost freq** times its pitch, with
  **Env gain** and **Env freq** for the envelope's effect on it).
- **Filter** (24 dB low-pass with **Reso** and **Filter env**, plus a high-pass), **Envelope** (Amp attack from Soft to
  Hard, Amp decay, Filter decay, Pitch mod), **Drive** (Overdrive or Clip) and **Velocity control** (Amp, Filter, Boost).
- **SYNTH / FX** (bottom right) swaps in the effects: **Chorus**, **Delay** (synced to Live's tempo or in ms),
  **Compressor** and **Hype**. The buttons at the bottom left turn each one on or off.
  The **Compressor** keeps the bass's loudness: it matches what comes in, then adds about 2.5 dB, so turning it
  on (or harder) beefs the bass up instead of turning it down. Hits get squashed fast while the body comes back up
  slowly, for punch, and a soft, slightly lopsided saturation around the **Threshold** adds grit that grows the harder
  it compresses. **Output** adds level on top; **Mix** blends in the dry bass (parallel compression).
- **Presets**: the arrows (or the Left / Right keys) step through them, click the name for the list, **SAVE** stores
  your own in Music / SliceLab / Bass Presets, **LOAD** opens a `.slbass` file.
- Every bass control is a plugin parameter, so Live can automate it.
- It's modelled on the Bassline's manual, not a copy of its sound: the details of each control's curve are our own.

## Drums (analog-style drum machine)
The **DRUMS** page is a drum machine in the style of the classic analog drum machines. Its sounds are
synthesised, not samples. It fills the whole window, like the Bass page.

Each voice is a model of the original analog circuit, built from its service manual's parts values (the
resonant filters each drum rings in, the trigger pulse networks, envelopes and output filters) and checked
against the manual's tuning table for pitch, decay and level. The kick's circuit is simulated in full: its
pitch jumps up for the first few milliseconds of a hit and, on loud hits, sighs down as it rings. The filters
keep ringing between hits, as the circuit does, so fast repeats don't restart from silence.

- **Voices**: Kick, Snare, Low / Mid / Hi tom, Rim shot, Clap, Cowbell, Cymbal, Open hat and Closed hat.
  Each has its own knobs (Level, Tune, Tone, Decay, Snappy or Length, as the voice has them). The toms switch to
  **congas**, the rim shot to **claves** and the clap to **maracas**. The closed hat cuts off the open hat.
  The original's own knobs work as they did: the kick's Tone and Decay, the snare's Tone (how much of its upper
  drum) and Snappy, the toms' tuning, and the cymbal's Tone and Decay. The extras are tuned to
  leave the original sound at 12 o'clock: Tune on the kick and snare, Tune and Tone on the hats. The hats' Tune
  moves their pitch up to an octave either way without changing the cymbal.
- **Analog / Hybrid** (top right of the Voices panel) switches between two drum machines. **Analog** is the
  machine above. **Hybrid** is a model of a later machine from the same family: its kick, snare, toms, rim shot
  and clap are analog circuits, modelled from its service manual's schematic (oscillators, envelopes, the
  noise source and the filters, from their resistor and capacitor values) and checked against the manual's
  reference waveforms. Its hi-hats, **Crash** and **Ride** were 6-bit samples in ROM on the original. The
  manual doesn't contain that data, so SliceLab synthesises the four samples itself (metallic tones and noise,
  cut to 6 bits) and plays them through a model of the original's playback circuit: the address counter,
  converter, envelope and filters. Ride and Crash take the Cowbell and Cymbal slots.
  Hybrid has its own knobs, shown in orange: Level on every voice, Tune and Decay where the original had them,
  the kick's Attack, the snare's Tone and Snappy. The hats also get a Tune knob the original didn't have: it
  moves their pitch up to an octave either way (12 o'clock is the original sound). Patterns, MIDI notes, Accent, Volume, Send, mute / solo and
  stems work the same in both. Switching machines lets the hits already playing ring on.
  A saved pattern remembers its machine and always plays on it, whichever machine is selected now. On the
  Grid each machine has its own Drums row (see Grid), so an Analog beat and a Hybrid beat can play together.
- **Hi-hat Decay** has a separate knob on Open hat and Closed hat in both Analog and Hybrid.
  At 0% you hear the initial transient. At 100%, the default, the full modeled decay plays through.
  Existing hat decay automation still sets the underlying modeled decay.
- **Click a voice's name** to hear it and to show its steps in the step row at the bottom. A click anywhere
  else in its column (a knob, Mute ...) selects it too, without playing it.
- **Accent** makes the trigger pulse taller, as on the original (a normal hit is 4 V, Accent at full makes it
  14 V): steps on the Accent lane, and notes played with velocity 110 or more. Accented hits are louder, and the
  kick's attack and pitch sigh get stronger.
  **Volume** is the level of all the drums.
- **Send** puts a voice through the **FX bus**: the **Wave Designer** (Attack adds or takes away punch, Sustain
  makes the ring longer or shorter; 12 o'clock leaves it alone), then a **Filter** (low-pass or high-pass, with
  Cutoff and Reso, when it's **On**). Voices not sent go straight out.
- **Filter automation**: each pattern can hold a cutoff for any step, and it holds until the next
  step that has one. Set them in the step row's **Cutoff** mode (click or drag up and down in a step; right-click
  removes one; **Clear** removes them all), or turn **Cutoff** while **Rec** is on and the pattern plays. **Auto**
  (in the Filter section) plays them; turning Cutoff while playing without Rec turns Auto off, for live control.
- **Playing them from MIDI**: the drums always listen on the **Drum MIDI ch** (10 by default) with the usual drum
  machine map: kick 36, rim 37, clap 39, snare 40, closed hat 42, low tom 45, open hat 46, mid tom 47, hi tom 50,
  cymbal 51, cowbell 56. With **Hybrid**, the **GM MIDI** switch uses General MIDI notes instead (snare 38,
  crash 49, ride 51). On the Drums page, the pads play them too: pad 1 is the kick, pad 2 the snare, and so on
  in the order on screen. A SliceLab track on the drum channel wins, as with the bass.
- **Pad steps** (in the step row) makes the pads program steps instead: pad 1-16 turns the selected voice's
  step 1-16 on or off (in the step row's edit mode), and the pad bank picks the steps: A 1-16, B 17-32,
  C 33-48, D 49-64. A pad past the pattern's end makes the pattern longer, 16 steps at a time.
- Every drum control is a plugin parameter, so Live can automate it.
- **Checking the drums against a real machine**: the hardware makes its sound with analog circuits (its
  firmware only runs the sequencer), so the way to check the sound is to record it. `Calibration/kit` (the Analog
  machine) and `Calibration/kit-hybrid` (the Hybrid machine) each hold a MIDI file per voice (8 normal hits, then
  8 accented, a second apart) and `TAKES.md`, the list of takes: every voice with its knobs centred, then each of
  the hardware's knobs at 5 positions (66 takes for Analog, 75 for Hybrid). Record the takes you can, name them as
  listed, then run `build/SliceLabCalibrate_artefacts/Release/SliceLabCalibrate compare <folder> [analog|hybrid]`.
  It renders SliceLab at the same settings and writes `REPORT.md`: pitch, decay (to -20 dB), brightness, accent
  and level for each take, with anything outside the tolerances marked. `SliceLabCalibrate kit <folder> [analog|hybrid]`
  writes a fresh kit.

## Sequencer
A step sequencer runs across the whole plugin: it plays the drums, the bass and **track pads** (a chopped sample plays in patterns once it's a track).

- **16 patterns** to start, and a new one is added whenever you record or save with all of them in use (up to 999), with up to **256 steps** per pattern (16 bars of 16ths).
  Each pattern belongs to one instrument: Drums Analog, Drums Hybrid, Bass, the Edit page's chops, or one sample
  track. Each instrument's page has a pattern bar for its own patterns.
- **The Sequencer page** shows one pattern at a time, named with its instrument ("Pattern 3 · Drums Analog"). ◀ ▶
  (or the Left / Right keys) step through **that instrument's** patterns. Click the pattern name to show another
  instrument's patterns, **Duplicate** it as a new pattern, clear its steps or reset its lanes.
- **Every pattern bar's menu** (Drums, Bass, Tracks and Sequencer) also has **Quantize** (snaps the pattern's
  recorded hits to the Quantize grid for good; Undo brings the played timing back) and **Delete this pattern**
  (if the Grid uses it, SliceLab asks first and removes its blocks).
- **Swing** and **Swing on** (8ths or 16ths) are with Prob, Flam, Step size and Length under the steps on the Drums
  and Sequencer pages, for the pattern on screen.
- **Double-click a block on the Grid** to show its pattern on its own instrument's page.
- **Timing**: when Live plays, the sequencer follows Live's song position (step 1 on each bar line) and tempo.
  When Live is stopped, **PLAY** runs it on its own at Live's tempo.
- **Step row** (Drums page): 16 steps of the voice you clicked. **1-16 / 17-32 / 33-48 / 49-64** each turn a page on or
  off (the last one on stays on); the pages on stack, one row of 16 each, so you can see up to all 64 steps at once,
  each cell numbered. The Sequencer page works the same way, each lane growing a row per page. Patterns over 64 steps
  show **◀ Bar 5 of 16 ▶** instead, one page at a time.
  Click a step to switch it on or off, or drag across to paint several.
- **Edit mode** decides what a click does: **Steps** (on / off), **Accent** (accents that step for every lane),
  **Prob** (plays only some of the time, by the Prob amount; shows %), **Flam** (a quieter grace hit just
  before; shows F), **Repeat** (2, 4 or 8 quick hits in the step; shows x2, x4, x8; click again to step through)
  or **Rand** (shows ?): on each step, of the voices with Rand there, one plays, picked at random each time
  (good for random tom fills).
- **Groove**: **Swing** pushes every second step later (Off = straight, 66% feels like triplets), **Prob** is the
  chance for Prob steps, **Flam** is the grace hit's spacing, **Step size** (1/8, 1/8T, 1/16, 1/16T, 1/32) and
  **Length** (1-256 steps) belong to the pattern.
- **SEQUENCER page**: every lane of the pattern on one grid. **+ ADD LANE** adds a drum voice, the bass or a **pad of one
  of your tracks** (up to 24 lanes). Choosing a lane
  for a different instrument opens a separate pattern. Click a lane's
  name to change its sound, clear it or remove it. **M** mutes a lane, **S** solos it (solo wins over mute), and **Length** gives a lane
  its own length (Pat = the pattern's), so lanes of 3 or 5 steps loop against 16 for polyrhythms.
- Chops and pads play like a pad hit and are let go near the end of the step (Note on slices stop there;
  One shot slices play out).
- **Bass lane**: **+ ADD LANE → Bass** gives the pattern its own bass notes, played by the Bass page's synth.
  Each on-step shows its note (C1 ...) and length (L2 = two steps). Drag a step up or down (or use the mouse
  wheel) to change its note; a click without dragging switches it off. In **Repeat** mode a click lengthens the note.
- **Drums: the pattern bar.** The bar above the voices shows the drum pattern you're on: a real pattern, the same
  one the Seq and Grid pages show, kept as you go, so there's nothing to save. Its own **Play** loops it.
  **Every drum pattern plays the knobs as they are now**, on the Drums page, the Seq page and the Grid alike: the
  sound belongs to the drum machine, not to the pattern, so a knob change is heard in every beat that machine
  plays. Opening a pattern never moves the knobs. Leaving the Drums page stops the loop.
- The top **Rec** on Drums records a **new** drum pattern, **recording the pads** onto its steps as it loops, like
  overdubbing on an MPC: from a stop it counts in (Rec's count-in bars, with the click) and starts the loop; while
  it plays it records straight away. Each hit lands on the nearest step, a hit of velocity 110 or more on the Accent
  lane too, and the loop keeps going, so you can add the kick, then the snare, then the hats. The pattern you were
  on stays as it is (if it's still empty, Rec records into it). **Overdub** (beside the bar's Play, or
  **Shift+Rec**) records on top of the pattern you're on instead. **Rec** or **Overdub** again (or Stop, or leaving
  the page) stops recording. One **Undo** takes back one pass (after Rec, to the pattern you were on).
- The **arrows** step through the selected machine's drum patterns; past the last one is a new, empty pattern.
  The bar's menu also has **Start new pattern**, **Open another drum pattern**, **Duplicate as a new pattern**
  (for a variation: you're on the copy afterwards, and the original stays as it was) and **Clear this pattern's
  steps**.
- **Each machine has its own patterns**, like two tracks sharing one page. Picking Hybrid brings up the Hybrid
  pattern you were last on (an empty one the first time), and Analog's waits until you pick Analog again. A drum
  pattern always plays on its own machine and goes on that machine's Grid row. Opening a pattern of the other
  machine switches the page to that machine.
- While the **Grid** plays (top Play), the pattern on the Drums page plays along with it in place of the Grid's
  Drums row for the machine selected (Analog or Hybrid). The other machine's row keeps playing, so you can try out
  a Hybrid beat over the Analog one you already arranged, or the other way round. With the Grid's **Loop** on, a
  new, empty drum pattern starts as long as the loop.
- Sets saved when the Drums page had a working pattern you saved by hand open with it as the pattern it was
  saved as, or, if it had changed since, as a new pattern of its own (the saved one stays as it was). Their saved
  drum patterns now play the knobs as they are.
- For live **takes**, **Rec** records the Bass synth on Bass and the selected track on the other pages.
  On Drums, choose **Record live drum hits** in the menu beside Rec. The source is fixed when you arm
  the take. A live drum take goes on the machine selected. Other instruments can sound in the
  background without adding notes to it.
  A bass key sounds for exactly as long as you hold it, while recording or not: the note being recorded
  isn't played back over your key, and a sequenced note of the same pitch ending doesn't cut it short.
  Takes save the played timing and velocity. During playback, **Quantize On** snaps recorded hit starts
  to the selected grid (1/64, 1/32, 1/16, 1/8 or 1/4, default 1/16). Toggle **Quantize Off** to hear
  the saved timing again. Bass notes keep their pitch and duration in both modes.
  Takes saved by an older version with quantization already applied retain their saved timing. The grid choice is independent of the pattern's step size.
  - Each take goes into the **next empty pattern** (the one on screen if it's empty), so every take is its own
    pattern. Combine them on the Grid.
  - The button beside Rec (**1 in · 2 bars ▾**, or just **▾** where there's less room) sets the **count-in**
    (1, 2 or 4 bars), the **take length** (1, 2, 4, 8 or 16 bars; 1 bar in and 4-bar takes to start with) (a take records all its bars even if Live's loop
    wraps back in the middle; the Drums, Bass and Tracks pages record until Rec again instead) and whether the **click** plays while recording (on
    unless you untick it). The click always plays during the count-in.
  - From a stop, Rec starts the sequencer and counts in exactly those bars at the tempo; recording starts on the
    next downbeat. If Live or the sequencer is already playing, the count-in starts at the next bar line.
    A hit just before the first step lands on it.
  - Rec turns solid red and shows the beats left of the count-in, then REC. It stops by itself at the end of the
    take (the pattern keeps playing). Press Rec again to finish early, or **Stop** to end both the take
    and playback. After a take ends, **Stop** also stops its automatic loop.
  - The click is only heard: it isn't in stems, exports or resampling.
- Not in this version: fills, live note repeat and recording knob moves.

When an older project opens, SliceLab splits mixed patterns into separate instrument patterns and updates the
Grid's blocks. A set saved on the old Patterns page opens on the Sequencer page.

## Grid (the song)
The **GRID** page builds a song from your patterns, one row per instrument: the **drums** (a **Drums Analog**
and a **Drums Hybrid** row, one per drum machine), the **bass**, and each
**track**, in the order you made them (track 1 at the top). A row shows up as soon as a pattern has steps for
that instrument. A drum pattern goes on the row of the machine it was made on, and that row's drop-down only
lists those patterns; both Drums rows can play at once. Sets saved before there were two rows move their Hybrid
patterns' blocks to the Hybrid row.

- Each row has a colour, a number, its name and sound, and a **Pattern** drop-down listing the patterns that
  play that instrument. Pick one, then **click an empty bar** on the row to place it. **Drag** a block to move it;
  **double-click** it to show that pattern on its own instrument's page (chops on the Sequencer page).
- The bar numbers along the top are the **ruler**: drag across them to mark the loop. Grid lines show bars, beats
  and (when zoomed in) 16ths.
- Use **Play** and **Stop** next to Undo and Redo to run the Grid arrangement. With Live playing, the
  arrangement follows Live's position. **Stop** silences the arrangement while Live keeps running.
- Keys along the bottom: **Loop** (loop the marked bars), **Mute / Solo** (shows an M and S button on each row), **Copy** and
  **Paste** (copy a block, then click free bars on the same row to drop copies; click Paste again or press Esc to
  stop), **Delete** (or the Delete key) and **Zoom − / +**. ⌘C and ⌘V work too.
- The banner's **Play** and **Stop** run the Grid arrangement from every page but Drums and Bass, where Play loops
  that page's own pattern. The Sequencer page has its own pattern audition.
- To mix in Live, **EXPORT** renders each Grid track as its own audio file (see below).

## Export (audio files for Live)
**EXPORT** (top right, on every page) opens **Export Grid tracks**. MIDI works as before; this is extra.

- The list is the **tracks on the Grid** that have blocks, with a picture of each track's arrangement. Each ticked
  track becomes **one WAV file** that plays its patterns in order, exactly as arranged: one Drums file, one file
  for the sample chops, one Bass file, and one for every other track. Each drum machine is its own file
  (Drums Analog, Drums Hybrid). Empty bars are silence. Every file starts
  at the first bar and is the same length, so they line up when you drop them in Live.
- Tracks muted on the Grid start unticked (tick one to export it anyway). **Select all / Select none** tick or
  untick them all. On a Drums row, **One file per voice** writes Analog Kick, Analog Snare ... (or Hybrid Kick ...) as separate
  files instead.
- **Length**: the **whole arrangement** (bar 1 to the end of the last block) or just the **Grid loop**.
  **Tempo** starts at Live's. **Last notes**: **Ring out** lets them ring past the end, **Cut at the end** stops
  every file exactly at the last bar, and **Loop-ready** makes the files exactly the bars with what rings past the
  end already sounding at the start, so they loop in Live without a gap.
- Rendering runs offline in a few seconds, on a copy of SliceLab, so Live doesn't play and nothing you hear changes.
- **More** has the two other ways to export:
  - **Export one pattern**: renders one pattern for a number of **Bars** (a shorter pattern repeats to fill them),
    one file per sound. **Ends**: **Loop-ready** or **With tail**. **Also export the full mix** adds "00 Full mix.wav".
  - **Record from Live**: records each sound while Live plays: click **Arm**, press play in Live, and it stops when
    Live stops (or click **Stop**). This catches everything Live's MIDI plays too. The files are padded back to
    the bar line, so they start on a bar; the folder says which one ("Recording from bar 9"). It keeps going with
    SliceLab's window closed, and the Export button shows **REC...** while it runs.
- **Quality**: stems come from the same engine you hear, after the Master volume, so they add up to the mix
  sample for sample. **32-bit float** (the default) keeps exactly what SliceLab makes and can't clip; **24-bit**
  files are smaller (it warns if anything went over 0 dB). **Sample rate** defaults to **Same as Live**, so Live
  plays the files with no conversion; 44.1, 48, 88.2 and 96 kHz are there too. Record from Live always uses
  Live's rate. Drum voice stems each get their own copy of the drum FX bus, so a voice sounds as in the mix.
- Each export makes its own folder (in Music/SliceLab Exports unless you pick another with **Folder**), with the
  files numbered. Sounds that make no sound aren't written. When it's done, drag **Drag the files into Live** onto Live and **hold ⌘ as you
  drop** so each file gets its own audio track (without ⌘, Live stacks them on one track), or click
  **Show in Finder**.

## Sample library (programs)
Like programs on the MPC: keep many chopped samples in one SliceLab and flip between them.
Each program is one sample with its own chops, pad settings, key / tempo / pitch, and chop settings.

- **◀ ▶** beside the program name (or the Left / Right arrow keys) step through the programs. The pads always show the program on screen, and your MIDI keyboard plays it.
- **LIBRARY** (Edit page, in the row under the header, next to the pad banks) lists every program with its key, BPM, number of chops and length. Click one to show it; double-click to rename.
- **+ ADD SAMPLES** opens your Mac's file browser: pick one or more audio files from any folder or drive. Each becomes a new program (the first fills the current program if it's empty). You can also drag several files onto the plugin at once, or drop files onto the open library.
- **DUPLICATE**, **RENAME** and **DELETE** work on the program on screen.
- **SAVE LIBRARY** writes every program to one `.slicelib` file; **OPEN LIBRARY** (or dropping a `.slicelib`) adds its programs, so you can reuse a set of chopped samples in other Live sets.
- MIDI **Program Change** messages switch programs too (program change 1 = program 1), on channels no track uses, so you can switch from a controller or a Live clip.
- Switching is instant: a program's pitch / tempo version is kept, and notes still sounding from the old program ring out.
- The whole library is saved in your Live set.

Loading a single sample (clicking the program name or dropping one file) replaces the sample in the program on screen.
Tracks are separate: use **Slice to new track** to play a program alongside others, each on its own MIDI channel.

## Tracks (Slice to New Track)

Once a sample is chopped, press the red **SLICE TO NEW TRACK** button. SliceLab copies the sample
and its chops into a new track and puts them on pads in order: chop 1 on pad 1, chop 2 on pad 2, and so on.
The plugin switches to the **TRACKS** view (use the EDIT / TRACKS switch at the top left to go back).

- **Rec on the Edit page** does it for you: the chopped sample becomes a track (or, if a track already plays it
  exactly as it is, that track), and Rec records a new pattern of its pads on the Tracks page. The Edit page is
  where you prepare a sample; its pads play on screen, and a track is what goes into patterns and on the Grid.
- **Sets from before** chops were tracks: patterns that played the Edit page's chops open as a new track of the
  sample that was on screen (the sound they played), chop 1 on pad 1 and so on, and the Grid's Chops row becomes
  that track's row, with the same blocks.

- **Your pads play what's on screen.** Pads and clips on SliceLab's own track arrive on MIDI channel 1,
  which always plays the page you're looking at: the program on the Edit page, the track shown on the
  Tracks page (page to another track and the pads play that one), or the bass or drums on their pages.
- **Every track also has its own MIDI channel, from 2 to 16**, for separate MIDI tracks in Live:
  track 1 gets channel 2, track 2 gets channel 3, and so on. Change it with **MIDI CH**. On each track,
  pad 1 is C1, pad 2 is C#1, and so on. All tracks can play at once from their own channels.
  (Sets saved before this change had track 1 on channel 1: it moves to a free channel when the set opens.)
- The sample editor's own slices also play on any other channel that no track uses.
- **Paging**: ◀ ▶ next to the track name, PREV TRACK / NEXT TRACK, the left/right arrow keys,
  or click the track name for a list.
- **Play / Stop** in the top banner play the Grid arrangement, as on every page.
  The track selection follows you to other pages, and the top **Rec** records it.
- **Pads**: click a pad to select it (even an empty one). Its settings show below the waveform:
  **CHOP** (which chop it plays, or None), Tune, Fine, Level, Pan, Attack, Decay, Reverse,
  One shot / Note on, and Mute group. Or click a chop on the waveform to put it on the selected pad.
  **RESET PADS** puts the chops back in order with their original settings.
- **PADS CUT** decides what a new hit stops. *Any pad* (the default): each hit stops whatever the track was
  playing, so one sound plays at a time. *Same pad*: hitting a pad again stops its own last hit, and other
  pads ring on. *Off*: hits overlap. Mute groups still work on top of this.
- **Recording patterns: each track's pattern bar.** The bar in the row with the top Play, Stop and Rec (with its own
  **Play**) shows the selected track's pattern: a real pattern, the same one the Seq and Grid pages show, so there's
  nothing to save. On the Tracks page **Rec** records a **new** pattern of the track's pads as it loops (each played
  pad gets its own lane; after a count-in from a stop), and the pattern you were on stays as it is. **Overdub**
  (beside the bar's Play, or **Shift+Rec**) records on top of the pattern you're on instead, straight away if it's
  playing. Rec or Overdub again stops, and the top **Play** loops it. Not happy with a take? One Undo takes it back
  (after Rec, to the pattern you were on). The **arrows** step through this track's patterns; **Start new pattern**
  in the bar's menu gives an empty one without recording. The menu also opens another of the track's
  patterns, **Duplicates** this one as a new pattern (for a variation) and **Clears** this pattern's steps.
  Deleting a pattern (the bar's menu, here or on the Seq page) empties it. Each track remembers the pattern it's on.
  While the Grid plays, it plays in place of that track's Grid row. (On the Seq and Grid pages, Rec records the
  selected track into a new pattern; on the Edit page, see above.)
- Each track keeps its own copy of the audio. Editing the sample afterwards doesn't change your tracks.
- **SAVE FILE** writes the track (audio, chops and pads) to a `.slicetrack` file. **LOAD FILE**
  (or dragging a `.slicetrack` onto the plugin) adds it as a new track on the next free channel.
  Tracks are also saved inside the Live set automatically.

### Playing tracks from separate MIDI tracks in Live
1. Put SliceLab on a MIDI track (say "SliceLab").
2. Make another MIDI track for each SliceLab track. In its **MIDI To** menus, choose the
   "SliceLab" track, then the track's channel ("2-SliceLab" for track 1, "3-SliceLab" for track 2,
   and so on: the MIDI CH field shows it). If you don't see the In/Out section, turn on Live's View > In/Out.
3. Clips on those MIDI tracks now play their own SliceLab track, each from its own pads.
   Clips on the SliceLab track itself send channel 1, so they play whatever is on screen.

## Building

### The easy way

Double-click **`Tools/build-and-install.command`** in Finder. It gets the latest changes for the
branch you have checked out, builds SliceLab, runs the tests and installs the VST3, AU and app.
Restart Ableton Live (or rescan plugins) afterwards. The first run takes several minutes.
It skips the tests when they already passed on exactly the same source (see `Tools/run-tests.sh`).

While working on SliceLab, **`Tools/run-tests.sh`** builds and runs only the tests: the quick loop.

To try a branch with work in progress (for example, Claude's branch):

```bash
git fetch origin
git checkout claude/intelligent-mayer-0wp4x7
```

then double-click the script. `git checkout main` takes you back.

### By hand

Needs macOS with Apple's Command Line Tools (`xcode-select --install`) and Python 3.
JUCE 8.0.10 is a git submodule in `external/JUCE`; CMake and Ninja go in a local `.tools/venv`.

```bash
git clone --recursive https://github.com/kevinoneill571-ux/SliceLab.git
cd SliceLab
python3 -m venv .tools/venv && .tools/venv/bin/pip install cmake ninja
```

(Already cloned without `--recursive`? Run `git submodule update --init --recursive`. JUCE and
Crate-Digger, in `external/crate-digger`, are both submodules.)

```bash
export PATH="$PWD/.tools/venv/bin:$PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
build/SliceLabTests_artefacts/Release/SliceLabTests      # engine + processor tests
```

### Build options and libraries

The code builds as two static libraries, which the plugin, the tests and
SliceBox (the hardware version) all link:

- **`SliceLabEngine`**: the processor, chopping, sample edits, analysis, the sequencer and the synths.
- **`SliceLabUI`**: the editor and its pages. The processor's `createEditor()` is here, so a program
  that links the engine links the UI too.

The libraries hold only SliceLab's code. Whatever links them also links the JUCE modules
(`juce::juce_audio_utils` and `juce::juce_dsp`), so JUCE is compiled once, in that program.

CMake options (`-D<option>=ON|OFF`):

| Option | Default | What it does |
| --- | --- | --- |
| `SLICELAB_WITH_DIG` | `ON` | The Dig page and its web view. `OFF` drops both (no WebKit needed on Linux); the Crate-Digger menu still works. |
| `SLICELAB_BUILD_PLUGIN` | `ON` when SliceLab is the top-level project | The VST3, the standalone app, and the AU on a Mac. |
| `SLICELAB_BUILD_TESTS` | `ON` when SliceLab is the top-level project | `SliceLabTests` and `SliceLabCalibrate`. |

The tests pass with Dig on or off. Settings and the Crate-Digger hand-off folder use the system's
app data folder: `~/Library/Application Support` on a Mac, `~/.config` on Linux.

Install:

```bash
A=build/SliceLab_artefacts/Release
codesign --force --deep -s - "$A/VST3/SliceLab.vst3" "$A/AU/SliceLab.component"
ditto "$A/VST3/SliceLab.vst3" ~/Library/Audio/Plug-Ins/VST3/SliceLab.vst3
ditto "$A/AU/SliceLab.component" ~/Library/Audio/Plug-Ins/Components/SliceLab.component
codesign --force --deep -s - "$A/Standalone/SliceLab.app" && ditto "$A/Standalone/SliceLab.app" /Applications/SliceLab.app
```

## Code map
- `Source/DigPage.*`, `Source/Dig/`: the Dig page (Crate-Digger's page, served by SliceLab, with SliceLab's sources, filters and Send to Edit)
- `Source/Chopper.*`: transient detection (spectral flux), regions, BPM grid, tempo guess
- `Source/Analysis.*`: key detection (chroma + key profiles), tempo detection, key/BPM from file names
- `Source/SampleOps.*`: destructive edits, WSOLA time-stretch, pitch shift
- `Source/SampleModel.*`: slice and track data, slice remapping after edits, zero-crossing snap
- `Source/BassSynth.*`: the Bass page's mono synth and its effects; `BassPresets.*`: factory and user presets
- `Source/DrumSynth.*`: the Drums page's 11 voices (circuit models; the parts are listed in the code), accent and FX bus (Wave Designer, filter)
- `Source/Calibration.*`, `Tools/CalibrateMain.cpp`: the recording kit and the comparison with recordings (the `SliceLabCalibrate` tool)
- `Source/HybridDrums.*`: the Drums page's Hybrid machine (circuit models from the schematic; the hi-hat and cymbal samples are synthesised at start-up)
- `Source/Sequencer.*`: patterns, lanes and steps, the song (rows of pattern blocks), recording, and the engine that plays them in time with Live
- `Source/StemExport.*`: stem export (offline pattern and song render, recording from Live, WAV files); `ExportPanel.*`: its panel
- `Source/HostOptions.h`: extras an app that shows SliceLab's editor can turn on (SliceBox's Import from a drive, SD-card export, Rec on the Sample tab); all off in the plugin
- `Source/PluginMain.cpp`: the plugin's entry point (`createPluginFilter`), kept out of the libraries
- `Source/PluginProcessor.*`: 32-voice slice sampler, MIDI-channel routing to tracks, undo, state save/load.
  The processor is in three files: `PluginProcessor.cpp` (audio, voices, undo, saving), `ProcessorPatterns.cpp`
  (recording takes, the Drums / Tracks / Bass pages' working patterns, erase, sequencer events) and
  `ProcessorLibrary.cpp` (tracks, `.slicetrack` files, pulling parts from other sets, programs, the library);
  `ProcessorDetail.h` holds helpers they share.
- `Tests/`: `CoreTests.cpp` runs the groups in `TestsEngine`, `TestsProcessor`, `TestsSampling`, `TestsBass`,
  `TestsDrums`, `TestsStems` and `TestsEditor` (`TestCommon.h`: `CHECK` and the test-sound helpers).
- `Source/WaveformView.*`, `PadGrid.*`, `Panels.*` (CHOP / TRIM / PAD / PROCESS tabs), `SamplerView.*` (the Edit page's Sample tab: Import, Library, recording), `BassView.*` (Bass page), `DrumView.*` (Drums and Sequencer pages), `GridView.*` (Grid page), `TrackView.*` (tracks view waveform and panel), `TuneStrip.*` (key / tempo / pitch strip), `LibraryPanel.*` (sample library list), `Widgets.*` (MPC-style fields and buttons), `Theme.h`, `PluginEditor.*`: UI

## Licence
SliceLab is free software under the GNU Affero General Public License v3 (see [LICENSE](LICENSE)). It is built with [JUCE](https://juce.com), used here under JUCE's AGPLv3 option.
