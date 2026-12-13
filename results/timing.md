# Steady timing runs (measured on the target)

Deadline: servo command sent within 2 ms of the sample stamp. Times in microseconds.

| run | cycles | missed | skipped_samples | wake_p50_us | wake_p99_us | wake_p999_us | wake_max_us | compute_max_us | total_p99_us | total_max_us | ai_share |
|---|---|---|---|---|---|---|---|---|---|---|---|
| A | 29984 | 9 | 21 | 250.1 | 1520.2 | 1679.9 | 3014.5 | 532.0 | 1564.3 | 3040.4 | 1.0 |
| B | 14980 | 8 | 33 | 396.6 | 1208.0 | 1731.1 | 4051.6 | 589.7 | 1241.4 | 4114.2 | 1.0 |
| C | 12945 | 486 | 2060 | 418.6 | 3248.5 | 11306.1 | 25135.8 | 9967.9 | 3812.9 | 45277.9 | 0.7 |
| D | 12 | 0 | 4999 | 456.0 | 937.0 | 970.3 | 974.0 | 59.7 | 976.6 | 1012.9 | 1.0 |
