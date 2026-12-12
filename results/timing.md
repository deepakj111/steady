# Steady timing runs (measured on the target)

Deadline: servo command sent within 2 ms of the sample stamp. Times in microseconds.

| run | cycles | missed | skipped_samples | wake_p50_us | wake_p99_us | wake_p999_us | wake_max_us | compute_max_us | total_p99_us | total_max_us | ai_share |
|---|---|---|---|---|---|---|---|---|---|---|---|
| A | 30019 | 2 | 2 | 205.0 | 417.0 | 843.7 | 2693.2 | 351.9 | 458.7 | 2944.4 | 1.0 |
| B | 14921 | 13 | 94 | 179.6 | 1251.2 | 1806.4 | 3409.6 | 565.4 | 1278.6 | 3458.1 | 0.9 |
| C | 14919 | 8 | 73 | 166.6 | 515.8 | 1384.4 | 6772.3 | 5489.7 | 540.7 | 7030.4 | 1.0 |
| D | 22 | 0 | 4999 | 289.9 | 1623.4 | 1711.0 | 1720.7 | 489.7 | 1680.5 | 1746.1 | 0.0 |
