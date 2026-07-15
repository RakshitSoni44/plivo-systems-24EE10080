# Run Log

| Run # | Profile | Delay (ms) | Miss Rate (%) | Overhead | Changes Made & Rationale                                                                                                                             |
| :---- | :------ | :--------- | :------------ | :------- | :--------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1     | A.json  | 40         | 25            | 1.02x    | Ran the default baseline code. Failed because dropped packets result in missed deadlines. Receiver has no buffer or recovery mechanism.              |
| 2     | B.json  | 40         | 78.8          | 1.02x    | Ran baseline on Profile B. Severe miss rate indicates much heavier packet loss or massive jitter spikes compared to A.                               |
| 3     | A.json  | 200        | 22.2          | 2.02x    | Implemented 1-frame FEC (Forward Error Correction). Failed due to bursting (2 packets dropped in a row) and slightly exceeding 2.0x bandwidth limit. |
| 4     | A.json  | 200        | 0             | 3.07x    | Switched to ARQ (NACKs). Perfect miss rate, but caused a "NACK storm" (3.07x overhead) by asking for future packets and having too short a cooldown. |
| 5     | A.json  | 200        | 0             | 1.08x    | Fixed ARQ logic: bounded NACKs to max_received and increased cooldown to 50ms. VALID run!                                                            |
| 6     | A.json  | 100        | 1.47          | 1.08x    | Shrank delay to 100ms. Barely INVALID. The network RTT + jitter for a NACK recovery slightly exceeds 100ms for ~1.5% of drops.                       |
| 7     | A.json  | 110        | 0.93          | 1.07x    | Bumped delay to 110ms. VALID on Profile A.                                                                                                           |
| 8     | B.json  | 110        | 5.27          | 1.27x    | Tested Profile B. Miss rate spiked, indicating heavy burst losses that our passive NACKing couldn't catch in time.                                   |
| 9     | B.json  | 110        | 5.53          | 1.31x    | Shrank NACK cooldown to 30ms to aggressively use bandwidth. Still failed, indicating a logic flaw.                                                   |
| 10    | B.json  | 130        | 5.67          | 1.36x    | Increased delay, but miss rate stayed high. Discovered "Tail Drop" flaw where max_received stops advancing during end-of-stream bursts.              |
| 11    | B.json  | 130        | 1.53          | 3.24x    | Re-introduced time-based expected sequence (20ms) to fix Tail Drops. Succeeded in dropping miss rate, but caused a NACK storm.                       |
| 12    | B.json  | 130        | 4.87          | 1.56x    | Increased Tail Drop patience to 60ms and NACK cooldown to 40ms. Fixed overhead, but wait times are now too long for 130ms delay.                     |
| 13    | B.json  | 130        | 4.87          | 2.07x    | Dropped patience to 40ms and cooldown to 30ms. Resulted in network congestion overhead > 2.0x.                                                       |
| 14    | B.json  | 150        | 2.93          | 1.67x    | Set mathematical sweet spot: 50ms Tail Drop patience and 50ms NACK cooldown. Congestion cleared. Increased delay to 150ms to allow round-trips.      |
| 15    | B.json  | 190        | 0.73          | 1.72x    | Bumped delay to 190ms to give replacement packets enough time to traverse Profile B's heavy jitter. FINAL VALID RUN.                                 |
