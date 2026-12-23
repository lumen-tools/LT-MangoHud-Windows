## What's new in 2.0.1

- **Remaining battery time follows what the PC really uses:** it is now the remaining capacity divided by the average power draw of the last 30 seconds, the same as in the [MangoHud RTSS Overlays](https://github.com/lumen-tools/MangoHud-RTSS-Overlays) and much like MangoHud on Linux. Before, it was Windows' own estimate, which follows a change of the load slowly, for example after starting a game. Windows' estimate is only used when the battery does not report its capacity or its power draw.

Everything else works as in 2.0.0.
