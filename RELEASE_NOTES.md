## What's new in 2.0.7

- **Better game detection.** A program counts as a game when it draws frames continuously and is neither a known desktop program (the list grew from about 80 to about 450 browsers, launchers, video players and tools) nor an ordinary Windows interface. A short burst of frames, such as scrolling in a window, is no longer enough. The rules follow RTSS's, but nothing is loaded into the game and RTSS is not needed.
- **Games from the folders of Steam, Epic, GOG and other stores** are recognized even while they draw only a few frames, for example on a loading screen.

Everything else works as in 2.0.6.
