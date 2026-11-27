# Languages

The menus and the HUD are translated into ten languages, chosen from the settings. Code:

| File | What it holds |
|---|---|
| `Source/PoolSnorkeler/SnorkelerLocalization.h/.cpp` | `ESnorkelerLanguage`, `ESnorkelerText`, the string table, the saved choice, device detection, parsing |
| `Source/PoolSnorkeler/SnorkelerPlayerController.h/.cpp` | the LANGUAGE chip on GAME SETTINGS, the LANGUAGE page, keys, console `Language` |
| `Source/PoolSnorkeler/SnorkelerHUD.h/.cpp` | every HUD string through the table, shrink-to-fit labels, line breaking without spaces |
| `Source/PoolSnorkeler/SnorkelerPlayerProfile.cpp`, `SnorkelerVenue.cpp` | tile labels, details and the home page summaries through the table |
| `Config/DefaultEngine.ini` | `CFBundleLocalizations` in `AdditionalPlistData` |

---

## 1. Which ten

Picked by where underwater hockey is played (CMAS world and continental championships, national
federations), weighting a language by how many playing nations use it:

| Language | Code | Underwater hockey nations it covers |
|---|---|---|
| English | `en` | Great Britain, USA, Canada, Australia, New Zealand, South Africa, Ireland, Singapore, Philippines |
| French | `fr` | France, Belgium, Canada (Quebec), Switzerland, Réunion, New Caledonia |
| Spanish | `es` | Spain, Colombia, Argentina, Ecuador, Mexico, Chile |
| German | `de` | Germany, Austria, Switzerland |
| Dutch | `nl` | Netherlands, Belgium |
| Italian | `it` | Italy |
| Portuguese | `pt` | Portugal, Brazil |
| Turkish | `tr` | Turkey |
| Japanese | `ja` | Japan |
| Chinese (Simplified) | `zh-Hans` | Singapore, China, Hong Kong (and Traditional-script readers, see 3) |

Next in line, if an eleventh is ever wanted: Hungarian, Czech, Korean, Afrikaans.

Register: French and Portuguese address the player formally (vous / você), the others informally (tú, du,
je, tu, sen); Japanese is polite. Portuguese is Brazilian (Brasil has the larger player base), Spanish is
neutral between Spain and Latin America.

## 2. How the strings work

Not UE's FText / `.locres` pipeline: that needs a gather step in the Localization Dashboard and compiled
`.locres` assets, and this project keeps everything as diffable C++ with no new .uassets.

* `ESnorkelerText` names every string. `SnorkelerTextRows` in the .cpp has **one row per string with all
  ten translations side by side**, through `SNORKELER_TEXT_ROW(Id, En, Fr, Es, De, Nl, It, Pt, Tr, Ja, Zh)`.
  The macro takes exactly ten strings, so a missing translation does not compile, and two `static_assert`s
  check there is one row per id, in enum order.
* `SnkText(ESnorkelerText::HudGoal)` is the string in the current language; `USnorkelerLocalization::Get(Id,
  Language)` a specific one; `Format(Id, { A, B })` fills `{0}`, `{1}` (FString::Format), so each language
  orders its own sentence.
* Strings are looked up as they are drawn, so a change applies on the next frame with no rebuild of
  anything. The language itself is cached after the first lookup.
* Labels drawn in capitals are written in capitals in the table. Nothing is upper- or lower-cased at run
  time: `FString::ToUpper` turns Turkish i into I instead of İ, and lower-casing would break German nouns.
  The "Short" rows are the forms used inside a sentence ("Female, left-handed, back").
* The source files are UTF-8 (UBT passes `/utf-8` to MSVC; clang assumes it).

To add a string: add the id to `ESnorkelerText` at the right place, add the row at the same place, use
`SnkText`. To add a language: add it to `ESnorkelerLanguage`, add a column to every row, a code, a native
label and a row and column to `SnorkelerLanguageNames`, and a `<string>` to `CFBundleLocalizations`.

What stays English on purpose: the position abbreviations (CF, LW ...) and formation names (2-3-1), which
are the sport's international notation; SI units (cm, s); console commands and log lines; the
`snorkeler.TouchDebug` readout; and the referees' table scoreboard in the world (section 6).

## 3. Choosing, saving, the device language

* `[/Script/PoolSnorkeler.SnorkelerLocalization] Language=fr` in GameUserSettings.ini, flushed at once,
  next to the venue and the player profile (same persistence as `docs/venues.md` section 5).
* No saved value (or an empty one) means **follow the device**: `FPlatformMisc::GetDefaultLanguage()`, on
  iOS the first of the user's preferred languages (`CFLocaleCopyPreferredLanguages`, which also reflects
  the per-app language in the iOS Settings app). Only the primary subtag counts, so `es-CO`, `pt-BR` and
  `nl-BE` all map; every `zh` variant maps to Simplified Chinese; anything else is English.
* The log says which: `[Language] ja (following the device; device reports 'ja-JP')`.
* `CFBundleLocalizations` lists the ten codes in the Info.plist, so iOS knows the app handles them.

## 4. Menu and controls

GAME SETTINGS gets a **LANGUAGE** chip at the right-hand end of its header (label, the language in use in
its own name, a chevron). The "Changes apply right away" / keys note that used to sit there moved to the
VENUE heading.

The **LANGUAGE** page (`ESnorkelerMenuPage::Language`, BACK returns to GAME SETTINGS): two rows of five
tiles. Each tile's label is the language's own name in capitals (FRANÇAIS, 日本語), the second line is its
name in the language the menu is in now, so a player stuck in a language they cannot read still finds
theirs. The language in use has the yellow outline and CURRENT pill. Choosing one saves it and redraws
the page in it at once. The header note reads "Using your device's language until you pick one" until a
choice is saved.

| Input | GAME SETTINGS | LANGUAGE |
|---|---|---|
| Touch / mouse | tap the LANGUAGE chip | tap a tile |
| Keys | **7** opens LANGUAGE (5 / 6 are GAME SPEED) | **1-9** and **0** pick the ten in order (the keyboard's top row), **BackSpace** back |
| Console | `Language fr`, `Language japanese`, `Language español`, `Language auto` | same |

`Language` takes a code (`zh`, `pt-BR`), an English or native name, or `auto` / `device` to forget the
choice. Menu actions: 104 opens the page, 350 + `ESnorkelerLanguage` picks one (340 is the GAME SPEED slider).

## 5. Text that does not fit

Translations run up to twice the English length (SUBAQUATIQUE for HOCKEY, SPIELEINSTELLUNGEN for GAME
SETTINGS), and Japanese and Chinese have no spaces. The HUD, which is the only place text can be measured:

* `FitUiTextSize(Text, Size, MinSize, ...)` shrinks a label to fit before `FitUiText` ellipsises it: the home
  wordmark (both lines at one size, down to 17 pt, inside `FSnorkelerMenuState::TitleMaxWidth`, the column
  width), sub-page titles (up to the header note or the LANGUAGE chip), game tile labels (to 17 pt), choice
  tile labels (to 13 pt) and the STICK button (15 to 11 pt). Nothing goes under 11 pt.
* Everything else in a fixed box is ellipsised to it: row labels, DIVE / RISE (1.6 radii), END GAME, RESUME,
  BACK, heading details (to the safe right edge), the header note (45 % of the screen), eyebrow and subtitle,
  the FLICK word.
* `DrawWrappedUiText` breaks a run that is wider than a line on its own between characters, which is how the
  game tiles' second lines wrap in Japanese and Chinese.
* Glyphs: the HUD draws with the engine's Roboto composite (`/Engine/EngineFonts/Roboto`), which covers every
  Latin letter used here including Turkish. For Japanese and Chinese, Slate's composite font cache falls back
  to the font's own fallback typeface, `/Engine/EngineFonts/Faces/DroidSansFallback`, a cooked engine asset
  referenced by Roboto itself, so it is packaged with it (`FCompositeFontCache::GetFontDataForCodepoint`).
  DroidSansFallback has a single weight, so bold CJK labels render at regular weight.

## 6. The scoreboard stays English

The referees' table scoreboard (`SnorkelerRefTable.cpp`) is `UTextRenderComponent`s drawing the engine's
distance-field Roboto, which has ASCII glyphs only, so its WHITE / BLACK / READY / PLAY! stay English. It is a
prop in the world, like a real pool's board. Translating it would need a text-render font asset with the
extra glyphs.

## 7. Verified and not verified

* Verified: the module compiles for the Mac editor target; the compile-time checks on the table.
* Not verified: not run in PIE or on a phone. What to check on device: the LANGUAGE page at 874 x 402 pt,
  Japanese and Chinese glyphs appearing (not boxes) in a cooked build, the wordmark in French / Spanish /
  Portuguese / Italian, German GAME SETTINGS titles against the LANGUAGE chip, the touch button labels in
  German and French, and a first launch with the phone set to each language.
