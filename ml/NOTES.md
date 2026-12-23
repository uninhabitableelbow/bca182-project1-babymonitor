# Cry classifier notes (WORK IN PROGRESS, paused 2026-12-23)

## State
- `export/` holds a TRAINED but PROVISIONAL model (first small run, 6016 training windows). Before this pause the header held
  random, UNTRAINED weights (marked "UNTRAINED"). Any board result made with that older header says nothing about cry detection.
- The locked test split has NOT been evaluated. Test results: NOT YET MEASURED. `results/test_set_usage.log` does not exist yet.
- Its cry labels were checked on spectrograms before any model existed. No model has been run on it.
- No playback audio file has been built. Board playback test: NOT YET MEASURED.

## Provisional validation result (PC-only, simulated board noise; these numbers chose the threshold, so they are optimistic)
90 cry clips, 640 non-cry clips (1.17 h). Threshold 0.65, "crying" = 4 of the last 5 windows, ends after 4 low windows.
Recall 0.922 (0.875 on the 16 clips with human-checked labels), precision 0.686, F1 0.787, 38 non-cry clips flagged,
36.6 false events per hour of (mostly hard) confuser sounds. Window AUC 0.953. **The false alarm rate is too high: the larger run is needed.**
Table: `results/validation.json`.

## C check (PC-only, `results/c_vs_python_first.txt`)
60 train/validation clips + 3 extreme signals, 1066 windows: largest difference in p 0.000252, level 0.0001 dB, 0 state differences.
`cry_state_t` 23568 bytes. Cortex-M4 object 18532 bytes (code + tables, -O2). Time is an ESTIMATE from operation counts:
0.5-1.3 ms per 32 ms frame, 4-10 ms per inference. The estimate was too low: firmware/NOTES.md reports 17.0 ms median, 18.7 ms max per
result measured on the board with the same code and layer sizes (untrained weights, same calculation). That is inside the 60 ms target.

## Data (not in git; `data/manifest.csv` lists every clip, licence, source group and split)
| Set | Licence (read at the source) |
|---|---|
| ESC-50, commit 33c8ce9 | CC BY-NC 3.0, per-clip credits in its LICENSE |
| FSD50K, Zenodo 4060432, 1931 chosen clips | per clip: CC0, CC BY, CC BY-NC, CC Sampling+ (see manifest) |
| donateacry-corpus, commit 6baf5ac | ODbL 1.0 / DbCL 1.0 |
| Mini LibriSpeech dev-clean-2 (OpenSLR 31) | CC BY 4.0 |

Non-commercial use only. The donateacry README asks users to e-mail its authors; that was not done.
Split is by Freesound uploader, app instance or speaker, joined when an audio fingerprint finds the same recording. No group is in two splits.
Used cry clips: train 320, validation 90, test 105 (39 from ESC-50/FSD50K, 66 donateacry). 585 clips excluded (584 cry, 1 singing duplicate):
496 donateacry and 5 FSD50K by the pitch/activity rule in `data/prep.py`, 79 donateacry by eye (`data/reviewed_out.txt`), 3 silent, 2 duplicates.
So the donateacry test cries are the clear ones, which makes the test easier than real life. Nobody listened to the clips.
Room noise is SYNTHETIC, shaped by `docs/evidence/mic-spectrum-20261223.csv`. Features use 290-3600 Hz only: this skips mains hum, and
part of the cries are 8 kHz phone recordings, so higher bands would let the model cheat.
Why on the device: audio never leaves the board, and RAM, flash and the time measured on the board fit the limits.

## Next commands (Git Bash, in `ml/`; PY=C:/Users/Administrator/bca182-tools/venv-ml/Scripts/python.exe)
1. `sh run.sh 40000 "m s l mlp lr" 14` (stopped just after it began; about 20 min or more for the windows, then training. The PC was at 100 % CPU)
2. `$PY train.py select` ; pick model, threshold and K/M on validation. Look at the false alarms by type and retrain if still too many.
3. `$PY make_final.py NAME thr K M C:/Users/Administrator/bca182-tools/datasets/runs/final.pt "note"` ; `$PY export_c.py <final.pt>` ;
   `$PY tests/test_c_vs_python.py <final.pt> 150`. Then rebuild the firmware.
4. Fix the rule baseline (`rule_score` in common.py) on train/validation and write baselines.json: a list of
   {"name":"lr","file":"lr_0.pt","thr":..,"K":..,"M":..} and {"name":"rule","args":[prom,lo,hi],"thr":..,"K":..,"M":..}.
5. ONCE, when everything is frozen: `$PY evaluate_test.py <final.pt> baselines.json`
6. `$PY playback/make_playlist.py`, play the MP3, then `$PY playback/score_playback.py board.log playback/schedule.csv`

## Unfinished / not tested
- Not run yet: evaluate_test.py, make_playlist.py, the baselines, the s/l/mlp/lr models.
- score_playback.py passes its tests on synthetic logs only. It finds the start marker from `lvl=<dBFS>` in the `cry p=` lines; without it use `--start-ms`.
- A full `data/prep.py` run after its last edits (only `prep.py relabel` was run).
