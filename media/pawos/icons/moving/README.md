# Pictures that move, once

Each file holds 24 frames side by side, see-through, at the size in its name. Show them at 20 frames a second.

| File | What happens | When |
|---|---|---|
| `glint` | Light runs over Paw Guard's shield. Starts and ends as the icon `guard` | Paw Guard's window opens, a check ends well, something was caught |
| `glintdog` | The same with the guard dog beside it. Starts and ends as `guarddog` | The same, while the guard dog is on |
| `dogsits` | The guard dog trots in, sits down and wags its tail. Starts as `guard`, ends as `guarddog` | The guard dog is switched on. Backwards when it is switched off |

They play once and never in a loop. With animations turned off (`SPI_GETCLIENTAREAANIMATION`, or the visual effects
in System), show the last frame at once. `python3 ../make_icons.py --moving` draws them again.
