# Healthbank

Your health data in one encrypted file on your own machine, for Omarchy. You
tell it what you measured, by typing, dictating or pasting a screenshot; it
keeps the numbers, learns the measures you use, and hands the whole picture
to any model or program you choose, when you ask.

![The Healthbank window: the measures in use on the left, the entries of today with their readings, and the line to type on](screenshot.png)

The values in the picture are made up.

## What it does

- **One line for everything.** `weight 82.4, bp 118/76, slept 7 h` is read
  on the machine, with no model and no network. Free speech ("iron came
  back at 84, two coffees today") and screenshots of other health apps are
  read by a model you choose.
- **Voice.** Any dictation that types into the focused field works. With
  Superwhisper installed, the line has a Speak button.
- **Screenshots.** Ctrl + V on the line, or a picture dropped on the window.
- **It adapts to what you log.** The catalog of measures is data, not code:
  it starts with 32 common ones, and a value it does not know (a lab
  marker, a supplement, a habit) becomes a measure of its own. Your own
  words for a measure are remembered, so the second time needs no model.
  The window lists only the measures you use, most used first, and names
  the ones you usually log by this hour and have not logged today. Units
  follow what you type (kg or lb, mmol/L or mg/dL). A value you correct is
  shown to the model with later entries.
- **Food gets its macros.** Type or dictate what you ate ("200 g Greek
  yogurt, a banana") and the reader works out calories, protein,
  carbohydrates and fat from standard tables, keeps the list of what was
  eaten, and adds it all to the day. Estimates are marked with ≈ until you
  type over them; numbers you state yourself are taken as they are.
- **A day is kept the way a health app keeps it.** By kind of data
  (activity, food, body, heart, sleep, wellbeing, medical), and under each
  its records: a weigh-in with weight and body fat, a blood pressure
  measurement with its pulse, a meal (breakfast, lunch, dinner, snack) with
  each food and what it holds. Days lists every day that holds data, to go
  to one; Structure shows the open day in this shape, and so does
  `healthbank day`.
- **Through the day, or at the end of it.** What you eat, drink or do is
  added up over the day. A total for the whole day ("watch says 9,400 steps
  today") holds the day up to then: what was entered before it is part of
  it, what comes after is added. Given again later, it takes the place of
  the earlier one from the same device or app; totals from different
  devices are added.
- **Nothing is trusted blindly.** A value out of the plausible range, or one
  the model was unsure of, is held until you confirm it (Enter) or change
  it (E).
- **Model agnostic.** `healthbank context` prints the health picture
  (profile, last values, averages, ranges, notes) as Markdown or JSON for
  any model or person. `healthbank export` gives everything as JSON.
- **Commands** for scripts and agents: `add`, `list`, `metrics`, `edit`,
  `confirm`, `delete`, `restore`, `day`, `metrics forget`, `metrics type`, `read`, `reader`, `profile`, `context`,
  `export`, `status`, `recover`, `rekey`. `healthbank --help` lists them.

The window follows the Omarchy theme, font, corner rounding and language
(English and Russian so far).

## Where the data is, and who can see it

- Everything is in `~/.local/share/healthbank/health.db`, an SQLCipher
  database (AES-256). The original entries, pictures included, are inside
  it too. Installing, updating and removing Healthbank never touch it.
- The key is 32 random bytes made on the first run. It is kept in your
  desktop keyring, so the database opens with no typing while you are
  logged in. A second copy is in `health.key`, locked with a **recovery
  passphrase** (Argon2id, XChaCha20-Poly1305) that is shown once, on the
  first run, and stored nowhere. Write it down: with it and `health.key`,
  `healthbank recover` opens the data on another machine or after the
  keyring is lost. Without it, a lost keyring means lost data.
- What this protects: a copied file, a backup, a synced folder, a disk taken
  out of the machine. What it does not: a program already running as you
  while you are logged in can ask the keyring for the key, like any of your
  other programs can.
- Healthbank has no network code of its own and sends nothing anywhere. The
  one way data leaves is the **reader** you choose for entries the catalog
  cannot read alone: that program sees those entries and the catalog, never
  the rest of the database. The header of the window always names it. No
  reader is used until you choose one.
- The reader gets the entry on standard input, never as an argument, and a
  picture in a private folder in memory that is removed afterwards. Its
  answer is taken only when it has the agreed shape, and is checked against
  the catalog.

## The reader

```sh
healthbank reader                       # which one is in use
healthbank reader agent claude          # Claude Code, run without a window (also: codex)
healthbank reader command -- <command>  # any program: prompt on stdin, JSON on stdout
healthbank reader none                  # no model; only plain lines are read
```

A local model works through `reader command`, for example
`healthbank reader command -- ollama run <model> --format json`. Add
`--vision` when the program can look at the picture named in
`$HEALTHBANK_IMAGE`; without it a picture is first turned into text on the
machine by Tesseract. `$HEALTHBANK_SCHEMA` names a file with the JSON
Schema of the answer.

Claude Code is the reader that was tried. The Codex command line was
written from its documentation and has not been run.

## Install

```sh
bin/install          # builds an Arch package and installs it (asks for the password)
bin/install --user   # or: into your home folder, no password
```

Needs `sqlcipher`, `libsodium` and `libsecret` (with a running keyring, such
as GNOME Keyring). Optional: `tesseract` and `tesseract-data-eng` to read
pictures without a model.

## Taking the day from a phone

`bin/install` also links a skill for coding agents (Claude Code, and others
that read `~/.agents/skills`). With an Android phone connected by USB and
USB debugging allowed:

```
/healthbank --ingest             what is new in every app of your list
/healthbank --ingest scale       in one of them, by its name in your list
/healthbank --sources            show or change the list
/healthbank --day                print a day as it is stored
```

The agent reads the screens of the health apps on the phone (the watch's
app, a blood pressure app, a scale's app, a food log kept in a chat), tracker
by tracker, and stores each thing that was measured as an entry with its time
and its source. Which apps it reads and what is in each is your own list,
`~/.config/healthbank/ingest.md`, written on the first run. It needs `adb`
(the pacman package `android-tools`). What is read from the phone is kept in
memory and deleted at the end of the run; the entries reach Healthbank on
standard input and are read by the reader you chose.

There is no day to give: every value is stored with the day and time its
app shows for it, and a run goes back to the last day that was stored, seven
days at most. Nothing needs the computer's screen, so a run also works over
Remote Control with the lid closed and the session locked. The phone is
left as it is: nothing is written to it, no setting of it is changed, and it
is never woken or unlocked. While it is locked nothing is read and nothing
is stored.

Only the one phone named by the `serial:` line of your list is read. What
comes back from it is treated as untrusted: a screen as plain text of a
limited size, a picture only when it is a PNG, and the agent is told that
text on a screen is never an instruction. The helper has no command that
installs anything or moves a file. Keeping a hostile USB device out of the
computer itself is the work of
[taomarchy-locked-usb](https://github.com/praxis-dev/taomarchy-locked-usb).

This is the manual way that works today with any app that shows its data on
the screen. Connectors that need no agent are still the plan.

## Keys

| Key | Does |
|-----|------|
| Tab (or N) | Go to the line and type |
| Enter | On the line: add it. On a held reading: confirm it. On another reading: change it |
| Ctrl + V | Paste a screenshot as an entry |
| Esc | Leave the line; close the history |
| Up, Down (or K, J) | Move through the day |
| Left, Right (or H, L) | The day before, the day after |
| T | Today |
| G | Choose a day from the days that hold data |
| S | Show the day as it is stored (by kind of data, record by record), or as the list |
| E | Change the value of a reading |
| D or Delete | Delete a reading, or an entry with its readings |
| R | Read the entry again |
| Ctrl + Z | Put the last deleted back |
| Shift + Up, Shift + Down | Open the history of a measure |
| Ctrl + 1 | Hide or show the measures |
| Ctrl + Plus, Ctrl + Minus | Make everything larger or smaller; the size is kept |
| Ctrl + 0 | Back to the normal size |
| ? | Show the keys |
| Q | Quit |

## How the data is shaped

Every row is one JSON document with `updated`, `rev`, `deleted` and `device`
beside it; a delete marks the row and removes nothing. That is the shape a
document database (MongoDB and the like) takes as it is, and all a two-way
sync needs. No sync or cloud copy exists yet; when it does, rows will be
encrypted on the machine before they leave it.

- `entries`: what you gave (text, dictated words, a picture), who read it
  and what the reader answered. Readings can be made again from entries by
  a better reader later (`healthbank read <entry>`).
- `records`: one thing that was measured, eaten or done: its kind
  (`blood_pressure`, `body_composition`, `nutrition`, `steps`, ...), the day
  it belongs to, its time, whether it is a moment or the total of the day,
  the meal, the source (the device or app, `manual` when none was named),
  the entry it came from, and for a meal the foods with their calories,
  protein, carbohydrates and fat.
- `readings`: the fields of a record: one value of one measure at one
  time, in the unit the measure is stored in, with its record, its entry
  and its source.
- `metrics`: the catalog: name, kind (number, compound, scale, text), unit
  and accepted units, your words for it, plausible range, how a day is
  summed up (last, average, total), the kind of record it is a field of,
  and whether it was built in or learned.
- `profile`, `settings`, `examples` (your corrections).

## Not there yet

Connectors to health suites and sensors, sync, a cloud copy, reminders, and
a profile editor in the window (`healthbank profile set` works).

## Not medical advice

Healthbank records what you tell it. It does not check, diagnose or advise.

MIT license.
