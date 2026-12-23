# Cry classifier notes (WORK IN PROGRESS, paused 2026-12-23)

## State (23 December 2026)
- `export/` holds the FINAL model `m_0`: medium CNN, 40,000 training windows. Threshold 0.60. "Crying" = 4 of the last 6 windows; it ends after 4 low windows.
- Model, threshold and rule were frozen in commit 85c68f9, before the test split was read. The test ran once (`results/test_set_usage.log`).
- Not measured yet: the same model on the board with sounds from a loudspeaker.

## Validation (PC only, simulated board noise; these clips chose the settings, so the numbers are optimistic)
90 cry and 640 non-cry clips (1.17 h): recall 0.911, precision 0.745, F1 0.820, 26 false events per hour. Table: `results/validation.json`.
Why this model: the large one was not better (F1 0.829 against 0.820 is 2 clips). The small one had fewer false alarms (10 per hour) but missed more cries (recall 0.79).

## Final test (PC only, simulated board noise, 105 cry and 1,043 non-cry clips, 1.95 h non-cry), `results/test.json`
| Classifier | TP | FN | FP | TN | Precision | Recall | F1 | False events per hour |
|---|---|---|---|---|---|---|---|---|
| **CNN (used)** | 91 | 14 | 58 | 985 | 0.611 | 0.867 | 0.717 | 31.2 |
| Logistic regression | 53 | 52 | 103 | 940 | 0.340 | 0.505 | 0.406 | 55.8 |
| Fixed rule (loud and tonal) | 77 | 28 | 167 | 876 | 0.316 | 0.733 | 0.441 | 92.6 |

Clean audio without the simulated board noise: TP 89, FN 16, FP 37, TN 1006. One hour of synthetic room noise: 0 false events.
Weak points: adult crying (4 of 8 flagged), screams (7 of 32), singing (8 of 37), cats (9 of 44), child speech (5 of 28). Speech: 0 of 187.
The false events per hour are for a set full of difficult sounds, not for a normal room.

## C check (PC only, `results/c_vs_python.txt`)
150 train/validation clips + 3 extreme signals, 2462 windows: largest difference in p 0.000168, 0 state differences. `cry_state_t` 23568 bytes, code + tables 18532 bytes.
Time on the board: 17.0 ms median per result, measured with the same layer sizes and earlier weights (`firmware/NOTES.md`).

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
1. Board console: `verbose on`. Play `datasets/playback/cry_playback.mp3` (14.0 min, 30 cry + 30 non-cry clips from the test split; not in git because of the licences).
2. `$PY playback/score_playback.py board.log playback/schedule.csv --out results`
The model must not be changed after the test. A changed model needs new test data.
To build everything again: `sh run.sh 40000 "m s l mlp lr" 14`, `train.py select`, `make_final.py`, `export_c.py`, `tests/test_c_vs_python.py`, `fit_baselines.py`, `evaluate_test.py`.

## Limits
- The scorer passes its tests on synthetic logs in the board's print format. No real board log was scored yet.
- Nobody listened to the clips. The donateacry clips are the clear ones, which makes the test easier than real life.
