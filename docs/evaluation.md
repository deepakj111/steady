# Evaluation on real wrist recordings

Everything on this page is simulation: recorded wrist motion plays the hand,
the same C code as the QNX target plays the controller, and a modelled servo
plays the spoon. Not tested on people.

## Data

[PADS](https://doi.org/10.13026/m0w9-zx22) is a public smartwatch study of
people with Parkinson's disease, other movement disorders and healthy
controls (PhysioNet, CC BY-NC-SA 4.0; citations in [NOTICE](../NOTICE)). We
use the first 60 subject IDs: 240 wrist recordings, four tasks each. The AI
never saw any of it: it is trained only on synthetic tremor.

- **Conversion** (`host/data/make_clips.py`): the wrist gyroscope's X and Y
  axes are integrated to angles and mapped to the bowl's pitch and roll (the
  model treats both axes alike). "Tremor" is the 3–12 Hz band; "voluntary
  motion" is the part below 2 Hz; the 2–3 Hz band, where intent and tremor
  overlap, is dropped, which makes the two easier to tell apart than in life.
- **Inclusion:** 68 recordings, from 50 people, have at least 0.3° rms of
  motion in the 3–12 Hz band. That is band motion, not diagnosed tremor: in
  the drinking task much of it is voluntary, and a healthy control drinking
  reaches 1.8°.
- **Who:** by recording, 35 Parkinson's (27 people), 18 other movement
  disorders, 5 multiple sclerosis, 2 atypical parkinsonism and 8 healthy
  controls. Of the 60 people, 33 have Parkinson's and 12 another movement
  disorder; the dataset does not say which, if any, have essential tremor,
  the group a tremor spoon is mainly for.
- **Tasks:** 49 of the 68 are a mimed drinking movement, the rest holding
  postures and resting.
- **Splits:** people, not recordings, are split by a hash of the subject ID
  (`split_of`): 70% train, 15% validation, 15% test. The gate's thresholds
  were tuned on train and validation. The 9 test recordings (6 people) were
  never used to tune anything. One later change, a floor on how small a
  tremor the gate will start on, was made after seeing a test recording with
  almost no tremor (0.03°); it changes no result with 0.3° or more.

## Metrics

- **Tremor removed:** 1 − rms(residual)/rms(tremor) of the angular tremor
  left at the bowl, over one full pass of the recording after a 3 s warm-up.
- **Made worse:** more than 5% more motion than an ordinary spoon.
- **Acted:** cancelled for at least 1% of the recording.
- **Spills:** the bowl tilts more than 5.7° from where the hand meant it to
  be, for at least 20 ms (soup 2.5 mm below the rim, 25 mm from the bowl's
  centre). It is an angular measure: it ignores acceleration and slosh, and
  it counts fast voluntary movement too.

## Results (hobby servo, 68 recordings)

| predictor | mean | median | worst | made >5% worse | ≥1° in the band (15): mean | spills, total |
|---|---|---|---|---|---|---|
| WFLC alone | 7% | 3% | −44% | 16 | 27% | 227 → 18 |
| AI alone | 16% | 7% | −55% | 13 | 39% | 227 → 17 |
| WFLC behind Steady's checks and gate | 9% | 0% | −0.1% | 0 | 28% | 227 → 21 |
| **Steady** | **15%** | 0% | **−0.5%** | **0** | **39%** | 227 → **16** |

Digital servo, Steady: mean 16%, 40% on the 15, worst −0.0%. "AI alone" still
has the loop's validity checks and cross-check; it only skips the referee's
choice and the gate.

**Steady, by group** (from `host/train/summarize.py`):

| group | recordings (people) | mean | median | acted | made worse | most motion added |
|---|---|---|---|---|---|---|
| all 68 | 68 (50) | 14.7% | 0.0% | 21 | 0 | 0.001° |
| ≥1° in the band | 15 (11) | 39.0% | 47.9% | 8 | 0 | 0.000° |
| held out from tuning | 9 (6) | 5.7% | 0.0% | 3 | 0 | 0.001° |
| drinking task | 49 (49) | 4.2% | 0.0% | 4 | 0 | 0.000° |
| holding and resting | 19 (12) | 41.6% | 48.8% | 17 | 0 | 0.001° |
| healthy controls in the 68 | 8 (8) | 0.0% | 0.0% | 0 | 0 | 0.000° |
| all 240 recordings | 240 (60) | 4.7% | 0.0% | 61 | 6 | 0.023° |
| all 36 healthy-control recordings | 36 (9) | −0.9% | 0.0% | 4 | 2 | 0.011° |

What it shows:

- **No harm, with the modelled servo.** On the 68, Steady made none worse.
  Over all 240 it never added more than 0.023° rms; the 6 it made more than
  5% worse in relative terms all had under 0.2° of band motion. It acted
  briefly on 4 of the 36 healthy-control recordings (at most 12% of the
  time), and made 2 of them worse, adding at most 0.011°.
- **The ≥1° group is mixed.** Its 15 recordings come from 11 people: 7
  Parkinson's, 5 other movement disorders, 2 multiple sclerosis and 1
  healthy control (drinking); 9 are drinking, 3 holding a stretched arm, 2
  resting and 1 holding a weight; 4 are from held-out people. Steady acts on
  8 and stands down on 7. The best four (84–91%) are from three people, all
  in the tuning split, and one is a resting recording, where nobody would be
  eating.
- **The AI's contribution.** On the 15, Steady removes 39% against 28% for
  the classic filter behind the same checks and gate. Per person (11 people,
  each person's recordings averaged), the AI adds 10.9 points, with a 95%
  interval of 4.2 to 19.2 from resampling people. The gate costs nothing
  there: the AI alone removes 39%, but alone it makes 13 of the 68 worse.
- **Held-out people: 6%.** On the 9 test recordings Steady removes 6% (9%
  digital), acting on 3 and making none more than 5% worse; the AI alone removes 14% and
  makes 2 of the 9 worse. The held-out set is small: treat it as a sanity
  check, not an estimate.
- **Spills.** 9 of the 68 recordings spill with an ordinary spoon. Steady
  stops all spills on the three worst (146, 53 and 12 → 0) and leaves the
  other six unchanged. 146 of the 227 come from one resting recording, and 3
  of the 9 are healthy controls drinking from an empty glass.

## Sensitivity: when the servo is not what the loop expects

The referee and the gate score the *prediction* against the measured hand
motion, not what the bowl did. If the servo does not do what it was told, or
the command arrives later than the loop planned, they cannot see it. Steady
on the 68 recordings, hobby servo:

| change | mean | worst | made worse | ≥1°: mean | spills, total |
|---|---|---|---|---|---|
| none (as above) | 14.7% | −0.5% | 0 | 39.0% | 227 → 16 |
| servo deadband 1° instead of 0.15° | 7.4% | −26.5% | 2 | 28.9% | 227 → 16 |
| servo lag 40 ms instead of 10, known to the loop | 11.5% | −0.5% | 0 | 30.2% | 227 → 20 |
| servo lag 40 ms, the loop assumes 10 | 7.4% | −1.6% | 0 | 19.0% | 227 → 90 |
| 10 ms of delay the loop does not know about | 13.4% | −2.3% | 0 | | 227 → 16 |
| 20 ms of unknown delay | 5.1% | −8.2% | 1 | | 227 → 59 |
| 40 ms of unknown delay | −6.6% | −51.1% | 15 | | 227 → **237** |

With 40 ms of unknown delay, Steady spills more than an ordinary spoon and
the gate stays open throughout.

The same-cycle cross-check (an AI far from a WFLC with a good record is
dropped at once) costs about half a point on the real recordings: without
it Steady removed 15.1% on average and 39.6% on the 15. In exchange, an AI
that turns against the tremor loses the servo within about 14 ms instead of
0.37 s (`tests/test_core.c`, `test_turncoat`). A device must measure its bus and servo
latency and feed it to the look-ahead, and should measure the result (a
bowl IMU or servo position feedback) and stand down on it.

## Limits of this evaluation

- One noise seed per recording and no confidence intervals; several
  recordings come from the same person (the summary counts people too).
- A watch sits above the wrist joint: it misses much of the wrist flexion
  that dominates essential tremor, and it is not a spoon.
- Comparison with published devices is not possible: a pilot study of a real
  stabilising spoon measured the spoon itself, on people, with the device on
  and off. These are simulated numbers.

## Reproduce

```bash
make host
python3 host/data/download_pads.py --subjects 60
python3 host/data/make_clips.py
python3 host/train/eval.py --clips host/data/pads_clips --name pads60_all   # all modes, both servos
python3 host/train/summarize.py results/eval_pads60_all.csv host/data/pads_clips/index.csv
```

The per-recording results stay on your machine: PADS is CC BY-NC-SA, so no
converted clip, per-recording result or PADS-trained model is in this
repository.
