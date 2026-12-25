# Healthbank

A personal health data store for Omarchy: a window (`healthbank`, C++ and Qt
Quick) and commands, on one encrypted database. Public. Health data is the
most private data there is: keep every personal detail and every real value
out of code, tests, commits and pictures. Tests and pictures use made-up
values.

Makase (`../taomarchy-makase`) and Notebook (`../taomarchy-notebook`) are the
design reference: same header, hairlines, rows, fields, key overlay,
colors, wording and README shape.

- `src/vault.*`: the key of the database: keyring, key file, recovery
  passphrase. The only code that touches the key.
- `src/store.*`: the database (SQLCipher through its C API) and every change
  to it. The only code that writes it.
- `src/catalog.*`: the measures: the built-in set, reading plain lines
  without a model, checking and applying what a reader proposes, learning.
  Plain functions.
- `src/reader.*`: the choice of model, the prompt, and running the model as
  a program. The only code that sends data out.
- `src/intake.*`: an entry from start to finish: saved, read locally or by
  the model, readings attached. The window and the commands both use it.
- `src/report.*`: the health picture for another model (`context`), and a
  day by kind of data and record (`day`, the Structure view).
- `src/backend.*`: the day, the measures and the history for the window.
- `src/main.cpp`: the commands, and the window when there is no command.
- `src/Main.qml`, `src/Mark.qml`: the window and the mark;
  `pkgbuild/healthbank.svg` repeats the mark for the app list.
- `src/theme.*`, `src/translator.*`: the same files as in Notebook.
- `skill/healthbank/`: the skill `/healthbank --ingest` for coding agents
  (`SKILL.md`) and `phone`, which reads an Android phone's screen over adb.
  Which apps are read is the user's list, `~/.config/healthbank/ingest.md`:
  no app list, device or account of any user goes into the skill.

## Rules

- The data is `$XDG_DATA_HOME/healthbank/` and holds the user's real health
  data. Never open, print, export, delete or rewrite it in a check. Try
  things with `XDG_DATA_HOME` set to a scratch folder; tests use a scratch
  folder and a keyring in memory (`MemoryKeyring`).
- `omarchy agent look app` does not pass your environment on: start the app
  as `-- env XDG_DATA_HOME=<scratch> build/healthbank`, or it makes and
  shows the user's real database. A scratch database leaves a key in the
  desktop keyring: remove it with
  `secret-tool clear app healthbank store <scratch>/healthbank`.
- Never ask a real model in a test: tests use a script as the reader
  (`useReader`).
- No health value, entry text, prompt or model answer goes to a log, a
  notification, a window title, an error message or a command's arguments.
  The prompt reaches a reader on standard input only.
- What a model answers is untrusted: `Catalog::parseProposal` takes it only
  in the agreed shape, `Catalog::apply` checks it against the catalog, and
  every `Text` that shows data sets `textFormat: Text.PlainText`. A model is
  run with no tools except looking at the one picture.
- The key never goes into a file unwrapped, an argument or the environment.
  A key is made only when there is no database and no key file.
- A file that is not a health database, or that the key does not open, is
  left as it is and reported.
- A new version must open a database an older one wrote. Add tables and
  fields with a default (`PRAGMA user_version`, `Store::SchemaVersion`);
  never rename or repurpose one. Fields the code does not know are kept on
  save (`raw` in `Metric`, `Reading`, `Entry`).
- Rows are never removed, only marked `deleted`; every write sets `updated`,
  `rev` and `device`. A later sync depends on it.
- Every reading is a field of a record (`Catalog::file`, at `Intake::finish`):
  the readings of one entry of one kind, time, meal and source. The kinds
  and their categories are `Catalog::types`. A reading with `span` `day` is
  the total of its day: `Store::attach` marks the earlier one of the same
  measure and source deleted, and `Catalog::days` takes such a total for the day up to its time
  and adds only what was entered after it.
- A value is stored in the unit of its measure (`Metric::unit`); the unit
  the user types is for display (`shown`).
- Only the user's own choice sets a reader (`reader` command, the offer in
  the window). The window always names the reader in its header.
- Every visible string is translated: `src/i18n/` (the English text is the
  key). A test fails when a `qsTr` string has no Russian. Built-in measures
  carry their Russian name in the catalog.
- Do not name a component's property, signal or function after one QML has
  (`left`, `top`, `state`, `escape`, `Button`).
- Never edit `/usr/share/omarchy`.

## Checks

```bash
bin/test
```

After a change to `src/`, run `bin/install --user` (or `bin/install`, which
asks for the password).
