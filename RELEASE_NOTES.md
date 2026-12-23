## What's new in 2.0.1

- **Remaining battery time follows what the PC really uses:** it is now the remaining capacity divided by the average of the last 25 readings of the power draw (12.5 seconds), as MangoHud calculates it on SteamOS. Before, it was Windows' own estimate, which follows a change of the load slowly, for example after starting a game. Windows' estimate is only used when the battery does not report its capacity or its power draw.

Everything else works as in 2.0.0.
