# Steady timing runs (measured on the target)

Deadline: servo command sent within 2 ms of the sample stamp. Times in microseconds.

| run | cycles | missed | skipped_samples | wake_p50_us | wake_p99_us | wake_p999_us | wake_max_us | compute_max_us | total_p99_us | total_max_us | ai_share |
|---|---|---|---|---|---|---|---|---|---|---|---|
| A | 30008 | 0 | 0 | 13.7 | 189.8 | 425.6 | 945.6 | 388.1 | 344.2 | 1627.0 | 1.0 |
| B | 14992 | 0 | 0 | 10.2 | 49.0 | 172.4 | 702.5 | 839.7 | 100.3 | 954.0 | 1.0 |
| C | 14999 | 0 | 0 | 9.9 | 30.3 | 87.5 | 703.7 | 440.5 | 53.9 | 792.0 | 1.0 |
| D | 3027 | 2 | 1971 | 43.1 | 1252.3 | 1383.6 | 1698.0 | 484.0 | 1291.0 | 5324.2 | 1.0 |
