## What's new in 2.0.4

- **Fixed: the overlay disappeared in the middle of a game and did not come back.** When HWiNFO is killed instead of closed, its own frame counting stays behind in Windows, fills up in less than a minute and then blocks that of other programs. LT MangoHud now ends such a leftover and starts its own counting again.
- **The overlay stays while Lossless Scaling scales the game**, also when Windows reports no frames of the game itself.
- If frames cannot be counted for a moment, the overlay shows "-" instead of 0.
- **"Like Linux" is now the default overlay size** (24 px on every screen, as MangoHud on Linux and SteamOS). If you have chosen a size yourself, it stays.

Also new since 2.0.0:

- **Remaining battery time follows what the PC really uses:** it is now the remaining capacity divided by the average of the last 25 readings of the power draw (12.5 seconds), as MangoHud calculates it on SteamOS. Before, it was Windows' own estimate, which follows a change of the load slowly, for example after starting a game. Windows' estimate is only used when the battery does not report its capacity or its power draw.

Everything else works as in 2.0.0.
