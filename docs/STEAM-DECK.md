# Steam Deck

It runs as a native Linux program, without Proton. Tried in Desktop Mode; Gaming Mode was not tried yet.

1. In Desktop Mode, unpack the archive and start `fgo-steamdeck.sh`. Everything it writes stays in `isolated/` beside it.
2. Give the launcher your game. The Deck recompiles it once.
3. For Gaming Mode: Steam, Add a Non-Steam Game, and choose `fgo-steamdeck.sh`. No compatibility tool.

**Start** opens the settings in the game. Hold **L2** and move the right stick for a pointer, **A** touches; the touch screen works
too. `./fgo-steamdeck.sh --preset performance` (or `balanced`, `quality`, `native3d`, `90hz`) chooses the settings first.

Measured in the heaviest battle that was tried, at 720p: 48.9 images per second with `performance`, 37.3 with the 3D at its full
size. The processor is the limit there.
