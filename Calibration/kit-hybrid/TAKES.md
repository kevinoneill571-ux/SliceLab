# Recording kit (Hybrid machine)

Each take is one recording of one voice from its own output. For every take:

1. Set every knob of the voice to 12 o'clock, its **Level fully right** and the **Accent** knob to 12 o'clock. Leave the voice out of the FX bus.
2. Turn the knob named in the table to the position shown.
3. Play the voice's MIDI file (channel 10, 120 BPM) into the machine and record its output, from a little before the first hit to a second after the last. 16 hits: 8 normal, then 8 accented.
4. Save the recording as the file name shown (WAV or AIFF, any sample rate, mono or stereo) in one folder.

The MIDI files use the notes in the table. If your machine is set to a different note map, change them to match.

Then run `SliceLabCalibrate compare <that folder> hybrid`: it writes REPORT.md there. Takes you skip are left out.

| File | Voice | MIDI file | Note | Knob | Position |
|---|---|---|---|---|---|
| bd_center.wav | Kick | bd.mid | 36 | (all centred) | 12 o'clock |
| bd_tune_000.wav | Kick | bd.mid | 36 | Tune | fully left |
| bd_tune_020.wav | Kick | bd.mid | 36 | Tune | 9 o'clock |
| bd_tune_080.wav | Kick | bd.mid | 36 | Tune | 3 o'clock |
| bd_tune_100.wav | Kick | bd.mid | 36 | Tune | fully right |
| bd_attack_000.wav | Kick | bd.mid | 36 | Attack | fully left |
| bd_attack_020.wav | Kick | bd.mid | 36 | Attack | 9 o'clock |
| bd_attack_080.wav | Kick | bd.mid | 36 | Attack | 3 o'clock |
| bd_attack_100.wav | Kick | bd.mid | 36 | Attack | fully right |
| bd_decay_000.wav | Kick | bd.mid | 36 | Decay | fully left |
| bd_decay_020.wav | Kick | bd.mid | 36 | Decay | 9 o'clock |
| bd_decay_080.wav | Kick | bd.mid | 36 | Decay | 3 o'clock |
| bd_decay_100.wav | Kick | bd.mid | 36 | Decay | fully right |
| sd_center.wav | Snare | sd.mid | 38 | (all centred) | 12 o'clock |
| sd_tune_000.wav | Snare | sd.mid | 38 | Tune | fully left |
| sd_tune_020.wav | Snare | sd.mid | 38 | Tune | 9 o'clock |
| sd_tune_080.wav | Snare | sd.mid | 38 | Tune | 3 o'clock |
| sd_tune_100.wav | Snare | sd.mid | 38 | Tune | fully right |
| sd_tone_000.wav | Snare | sd.mid | 38 | Tone | fully left |
| sd_tone_020.wav | Snare | sd.mid | 38 | Tone | 9 o'clock |
| sd_tone_080.wav | Snare | sd.mid | 38 | Tone | 3 o'clock |
| sd_tone_100.wav | Snare | sd.mid | 38 | Tone | fully right |
| sd_snappy_000.wav | Snare | sd.mid | 38 | Snappy | fully left |
| sd_snappy_020.wav | Snare | sd.mid | 38 | Snappy | 9 o'clock |
| sd_snappy_080.wav | Snare | sd.mid | 38 | Snappy | 3 o'clock |
| sd_snappy_100.wav | Snare | sd.mid | 38 | Snappy | fully right |
| lt_center.wav | Low tom | lt.mid | 43 | (all centred) | 12 o'clock |
| lt_tune_000.wav | Low tom | lt.mid | 43 | Tune | fully left |
| lt_tune_020.wav | Low tom | lt.mid | 43 | Tune | 9 o'clock |
| lt_tune_080.wav | Low tom | lt.mid | 43 | Tune | 3 o'clock |
| lt_tune_100.wav | Low tom | lt.mid | 43 | Tune | fully right |
| lt_decay_000.wav | Low tom | lt.mid | 43 | Decay | fully left |
| lt_decay_020.wav | Low tom | lt.mid | 43 | Decay | 9 o'clock |
| lt_decay_080.wav | Low tom | lt.mid | 43 | Decay | 3 o'clock |
| lt_decay_100.wav | Low tom | lt.mid | 43 | Decay | fully right |
| mt_center.wav | Mid tom | mt.mid | 47 | (all centred) | 12 o'clock |
| mt_tune_000.wav | Mid tom | mt.mid | 47 | Tune | fully left |
| mt_tune_020.wav | Mid tom | mt.mid | 47 | Tune | 9 o'clock |
| mt_tune_080.wav | Mid tom | mt.mid | 47 | Tune | 3 o'clock |
| mt_tune_100.wav | Mid tom | mt.mid | 47 | Tune | fully right |
| mt_decay_000.wav | Mid tom | mt.mid | 47 | Decay | fully left |
| mt_decay_020.wav | Mid tom | mt.mid | 47 | Decay | 9 o'clock |
| mt_decay_080.wav | Mid tom | mt.mid | 47 | Decay | 3 o'clock |
| mt_decay_100.wav | Mid tom | mt.mid | 47 | Decay | fully right |
| ht_center.wav | Hi tom | ht.mid | 50 | (all centred) | 12 o'clock |
| ht_tune_000.wav | Hi tom | ht.mid | 50 | Tune | fully left |
| ht_tune_020.wav | Hi tom | ht.mid | 50 | Tune | 9 o'clock |
| ht_tune_080.wav | Hi tom | ht.mid | 50 | Tune | 3 o'clock |
| ht_tune_100.wav | Hi tom | ht.mid | 50 | Tune | fully right |
| ht_decay_000.wav | Hi tom | ht.mid | 50 | Decay | fully left |
| ht_decay_020.wav | Hi tom | ht.mid | 50 | Decay | 9 o'clock |
| ht_decay_080.wav | Hi tom | ht.mid | 50 | Decay | 3 o'clock |
| ht_decay_100.wav | Hi tom | ht.mid | 50 | Decay | fully right |
| rs_center.wav | Rim shot | rs.mid | 37 | (all centred) | 12 o'clock |
| cp_center.wav | Clap | cp.mid | 39 | (all centred) | 12 o'clock |
| rd_center.wav | Ride | rd.mid | 51 | (all centred) | 12 o'clock |
| rd_tune_000.wav | Ride | rd.mid | 51 | Tune | fully left |
| rd_tune_020.wav | Ride | rd.mid | 51 | Tune | 9 o'clock |
| rd_tune_080.wav | Ride | rd.mid | 51 | Tune | 3 o'clock |
| rd_tune_100.wav | Ride | rd.mid | 51 | Tune | fully right |
| cr_center.wav | Crash | cr.mid | 49 | (all centred) | 12 o'clock |
| cr_tune_000.wav | Crash | cr.mid | 49 | Tune | fully left |
| cr_tune_020.wav | Crash | cr.mid | 49 | Tune | 9 o'clock |
| cr_tune_080.wav | Crash | cr.mid | 49 | Tune | 3 o'clock |
| cr_tune_100.wav | Crash | cr.mid | 49 | Tune | fully right |
| oh_center.wav | Open hat | oh.mid | 46 | (all centred) | 12 o'clock |
| oh_decay_000.wav | Open hat | oh.mid | 46 | Decay | fully left |
| oh_decay_020.wav | Open hat | oh.mid | 46 | Decay | 9 o'clock |
| oh_decay_080.wav | Open hat | oh.mid | 46 | Decay | 3 o'clock |
| oh_decay_100.wav | Open hat | oh.mid | 46 | Decay | fully right |
| ch_center.wav | Closed hat | ch.mid | 42 | (all centred) | 12 o'clock |
| ch_decay_000.wav | Closed hat | ch.mid | 42 | Decay | fully left |
| ch_decay_020.wav | Closed hat | ch.mid | 42 | Decay | 9 o'clock |
| ch_decay_080.wav | Closed hat | ch.mid | 42 | Decay | 3 o'clock |
| ch_decay_100.wav | Closed hat | ch.mid | 42 | Decay | fully right |
