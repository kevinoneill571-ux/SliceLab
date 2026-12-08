# Recording kit

Each take is one recording of one voice from its own output. For every take:

1. Set every knob of the voice to 12 o'clock, its **Level fully right**, the **Accent** knob to 12 o'clock and the toms, rim shot and clap switches to Tom, Rim and Clap. Leave the voice out of the FX bus.
2. Turn the knob named in the table to the position shown.
3. Play the voice's MIDI file (channel 10, 120 BPM) into the machine and record its output, from a little before the first hit to a second after the last. 16 hits: 8 normal, then 8 accented.
4. Save the recording as the file name shown (WAV or AIFF, any sample rate, mono or stereo) in one folder.

Then run `SliceLabCalibrate compare <that folder>`: it writes REPORT.md there. Takes you skip are left out.

| File | Voice | MIDI file | Knob | Position |
|---|---|---|---|---|
| bd_center.wav | Kick | bd.mid | (all centred) | 12 o'clock |
| bd_tune_000.wav | Kick | bd.mid | Tuning (in the Accent section) | fully left |
| bd_tune_020.wav | Kick | bd.mid | Tuning (in the Accent section) | 9 o'clock |
| bd_tune_080.wav | Kick | bd.mid | Tuning (in the Accent section) | 3 o'clock |
| bd_tune_100.wav | Kick | bd.mid | Tuning (in the Accent section) | fully right |
| bd_tone_000.wav | Kick | bd.mid | Tone | fully left |
| bd_tone_020.wav | Kick | bd.mid | Tone | 9 o'clock |
| bd_tone_080.wav | Kick | bd.mid | Tone | 3 o'clock |
| bd_tone_100.wav | Kick | bd.mid | Tone | fully right |
| bd_decay_000.wav | Kick | bd.mid | Decay | fully left |
| bd_decay_020.wav | Kick | bd.mid | Decay | 9 o'clock |
| bd_decay_080.wav | Kick | bd.mid | Decay | 3 o'clock |
| bd_decay_100.wav | Kick | bd.mid | Decay | fully right |
| sd_center.wav | Snare | sd.mid | (all centred) | 12 o'clock |
| sd_tone_000.wav | Snare | sd.mid | Tone | fully left |
| sd_tone_020.wav | Snare | sd.mid | Tone | 9 o'clock |
| sd_tone_080.wav | Snare | sd.mid | Tone | 3 o'clock |
| sd_tone_100.wav | Snare | sd.mid | Tone | fully right |
| sd_snappy_000.wav | Snare | sd.mid | Snappy | fully left |
| sd_snappy_020.wav | Snare | sd.mid | Snappy | 9 o'clock |
| sd_snappy_080.wav | Snare | sd.mid | Snappy | 3 o'clock |
| sd_snappy_100.wav | Snare | sd.mid | Snappy | fully right |
| lt_center.wav | Low tom | lt.mid | (all centred) | 12 o'clock |
| lt_tune_000.wav | Low tom | lt.mid | Tune | fully left |
| lt_tune_020.wav | Low tom | lt.mid | Tune | 9 o'clock |
| lt_tune_080.wav | Low tom | lt.mid | Tune | 3 o'clock |
| lt_tune_100.wav | Low tom | lt.mid | Tune | fully right |
| mt_center.wav | Mid tom | mt.mid | (all centred) | 12 o'clock |
| mt_tune_000.wav | Mid tom | mt.mid | Tune | fully left |
| mt_tune_020.wav | Mid tom | mt.mid | Tune | 9 o'clock |
| mt_tune_080.wav | Mid tom | mt.mid | Tune | 3 o'clock |
| mt_tune_100.wav | Mid tom | mt.mid | Tune | fully right |
| ht_center.wav | Hi tom | ht.mid | (all centred) | 12 o'clock |
| ht_tune_000.wav | Hi tom | ht.mid | Tune | fully left |
| ht_tune_020.wav | Hi tom | ht.mid | Tune | 9 o'clock |
| ht_tune_080.wav | Hi tom | ht.mid | Tune | 3 o'clock |
| ht_tune_100.wav | Hi tom | ht.mid | Tune | fully right |
| rs_center.wav | Rim shot | rs.mid | (all centred) | 12 o'clock |
| cp_center.wav | Clap | cp.mid | (all centred) | 12 o'clock |
| cp_length_000.wav | Clap | cp.mid | Offset (clap length) | fully left |
| cp_length_020.wav | Clap | cp.mid | Offset (clap length) | 9 o'clock |
| cp_length_080.wav | Clap | cp.mid | Offset (clap length) | 3 o'clock |
| cp_length_100.wav | Clap | cp.mid | Offset (clap length) | fully right |
| cb_center.wav | Cowbell | cb.mid | (all centred) | 12 o'clock |
| cy_center.wav | Cymbal | cy.mid | (all centred) | 12 o'clock |
| cy_tone_000.wav | Cymbal | cy.mid | Tone | fully left |
| cy_tone_020.wav | Cymbal | cy.mid | Tone | 9 o'clock |
| cy_tone_080.wav | Cymbal | cy.mid | Tone | 3 o'clock |
| cy_tone_100.wav | Cymbal | cy.mid | Tone | fully right |
| cy_decay_000.wav | Cymbal | cy.mid | Decay | fully left |
| cy_decay_020.wav | Cymbal | cy.mid | Decay | 9 o'clock |
| cy_decay_080.wav | Cymbal | cy.mid | Decay | 3 o'clock |
| cy_decay_100.wav | Cymbal | cy.mid | Decay | fully right |
| oh_center.wav | Open hat | oh.mid | (all centred) | 12 o'clock |
| oh_tone_000.wav | Open hat | oh.mid | Tone | fully left |
| oh_tone_020.wav | Open hat | oh.mid | Tone | 9 o'clock |
| oh_tone_080.wav | Open hat | oh.mid | Tone | 3 o'clock |
| oh_tone_100.wav | Open hat | oh.mid | Tone | fully right |
| oh_decay_000.wav | Open hat | oh.mid | Decay | fully left |
| oh_decay_020.wav | Open hat | oh.mid | Decay | 9 o'clock |
| oh_decay_080.wav | Open hat | oh.mid | Decay | 3 o'clock |
| oh_decay_100.wav | Open hat | oh.mid | Decay | fully right |
| ch_center.wav | Closed hat | ch.mid | (all centred) | 12 o'clock |
| ch_tone_000.wav | Closed hat | ch.mid | Tone | fully left |
| ch_tone_020.wav | Closed hat | ch.mid | Tone | 9 o'clock |
| ch_tone_080.wav | Closed hat | ch.mid | Tone | 3 o'clock |
| ch_tone_100.wav | Closed hat | ch.mid | Tone | fully right |
