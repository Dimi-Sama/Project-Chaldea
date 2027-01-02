# In-game settings, FPS counter and virtual touch pointer

Works on Windows and Linux / Steam Deck with the Vulkan renderer (the launcher's default). Your controller mapping is
unchanged.

## Opening the menu

* **F1** on the keyboard, or **Start** (Menu ☰ / Options) on a gamepad. **F2** cycles the FPS counter
  (off → compact → advanced) without opening the menu.
* **F3**, or **Start** then **A**: the cards of your deck, with their pictures. **A / Enter** takes a card or leaves it out, **LT / RT** or
  **Home / End** page, **LB / RB** or **Tab** filter, **Y / N** leaves the choice to the game (Mash and the newest cards), **X / C** clears it, **B / Escape** is done. A finger
  or the mouse works too. On owned cards, the detail pane shows your copy count (`Owned: xN`); pressing **G** or **+ Copy** warns once and then adds another copy of the card (for NP2–NP5 Servants or MLB Craft Essences) to your Master (and into the deck if there are fewer than 30 cards). Two extra tabs, **+ Servants** and **+ Craft Essences**, show cards you have not summoned yet: the first press
  warns you, and the second adds the card to your Master for good (and into the deck if there are fewer than 30 cards). On those two tabs, **F** or **Base only** / **All prints** toggles showing only base prints (Ascension 0, non-foil). The machine reads at most 30 cards; the choice is saved with the Master, and
  when you close the screen Load Deck is pressed for you (press it yourself when a window of the game was in the way).
* In the menu: **D-pad / left stick** or **arrow keys** move and change, **A / Enter** change or press a button,
  **LB / RB** or **Tab** switch pages, **Y** Apply (save), **X** this page's defaults, **B / Escape / Start / F1** close.
  Mouse and touch: click a page, a row (left third of a value steps back) or a button; outside the panel closes it.
* Closing without Apply discards the changes (live previews go back). The game keeps running while the menu is open
  and receives no input from you.

## Pages

| Page | Settings | When it takes effect |
| --- | --- | --- |
| Graphics | Preset; **3D render scale** (Original = the game's own dynamic 3D resolution; above 60 FPS its controller does not fit, and Dynamic Quality is used: at most 25 % smaller, only while the graphics card cannot keep the rate. Native = full size) | at once |
| | Output resolution, frame-rate target (above 60 is experimental), TAA, shadows, bloom, depth of field, motion blur | next start (marked *restart*) |
| Display | FPS counter (off / compact / advanced), its corner, advanced telemetry on/off, menu size, safe area | at once |
| | Window (original placement / window / full screen) | at once |
| Controls | your current bindings (read only); virtual touch pointer options; "Start opens this menu" | at once |
| General | volume | at once |
| | language, sound on/off | next start |

Settings are saved in the launcher's own settings files, so the launcher shows the same values next time. If a start
with new *restart* settings fails before the game settles, the next start puts the previous values back and tells you.

## FPS counter

* **Compact**: presented frames per second and frame time.
* **Advanced**: graphics API and GPU; presented FPS with the frame-rate target; rendered frames and game simulation
  steps per second (the game's speed is 60 steps per second); frame-time average and p50/p95/p99; game-thread CPU time
  and GPU frame time; the output resolution and window; **the real 3D resolution** (the game often draws its 3D scene
  below the output resolution — e.g. 853×480 inside 1280×720 on the Steam Deck); the 3D scale; TAA; the game mode.
* "Advanced telemetry: Off" turns all extra measurement off; the compact counter costs no measurable FPS.

## The game's menus with a controller

Outside battles a gold frame goes from button to button (names of an Xbox / a PlayStation controller):

* **D-pad or left stick**: to the next button that way. **A / Cross** presses it (hold = a long press).
* **B / Circle**: back: the "Back" arrow, or the cross of a window. It never presses "End Game".
* **LB, RB / L1, R1**: the pages at the right edge (Terminal, Formation, ...), one up or down; A opens it.
* **Right stick**, up and down: moves a list.
* **Cards**: A takes the card, left and right choose the slot, A puts it there, B puts it back.

The frame goes away when you touch the screen or use the mouse, and comes back with the controller. In battle the controller
is the game's, as before. "Virtual touch pointer: Off" on the Controls page turns this off too.

## Virtual touch pointer (controller)

For everything that the frame does not reach, such as skills in battle:

* **Hold LT (L2)** — a pointer appears; move it with the **right stick**, **A** touches (hold = keep touching, move while
  holding = drag). While LT is held, A does not dash (RB still does); everything else works normally.
* **Back / View / Share** — pointer mode for menus: both sticks and the d-pad move it, **A** touches, **B** or **Back**
  leaves. The game ignores the controller while this mode is on.
* Speed and dead zone are on the Controls page. A button that a custom bindings file uses for a game action is never
  taken by the pointer or the menu.
