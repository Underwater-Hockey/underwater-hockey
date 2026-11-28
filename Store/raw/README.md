# Store/raw - device captures

Raw iPhone screenshots (side button + volume up, 2622 x 1206 on an iPhone 16 Pro) and screen
recordings for the App Store page. `Scripts/gen_store_assets.py shots` composes the 6.9-inch set
from them; `preview` encodes the app preview from `preview.mov`.

Name each file by its shot key from `Store/captions.json`: `dive.png`, or several takes as
`dive_a.png`, `dive_b.png` (the first take alphabetically is used unless `--take b` is given).
Keys: dive, mask, flick, six, goal, venues, player, setup. Stage each one in a Development build
with `PhotoMode <key>` in the on-device console (docs/app_store_assets.md 4.1 and 10).
