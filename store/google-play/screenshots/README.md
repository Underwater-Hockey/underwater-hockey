# Play screenshots

Play wants 2 to 8 phone screenshots of the real game. Landscape 16:9 at 1920×1080 is ideal.

1. Open the editor, press Play in `PoolLevel` (add a few bots: `AddBot Black`, `AddBot White`).
2. Line up a shot and type `HighResShot 1920x1080` in the console (` key). Files land in
   `Saved/Screenshots/WindowsEditor/`. `snorkeler.TouchControls 1` first if you want the
   touch overlay in the picture.
3. Good shots: a duck-dive from the surface, a flick in the air, a steal at the bottom, the
   first-person mask view, a referee GOAL signal, the whole court from above.
4. Run `python Scripts/gen_store_assets.py shots Saved/Screenshots/WindowsEditor`.
   The cropped, Play-ready PNGs land in `store/google-play/screenshots/out/` (gitignored).

Screenshots from a real phone (power + volume down) are even better once the Android build runs.
