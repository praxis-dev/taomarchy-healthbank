---
name: healthbank
description: Healthbank, the user's encrypted health data store. `/healthbank --ingest [source ...] [--day <date>]` collects the day's health data from the apps on the user's Android phone, connected by USB (health and fitness apps, a blood pressure app, a food log kept in a chat), and stores every value in Healthbank; `/healthbank --sources` shows or changes the list of apps it reads; `/healthbank` alone or `/healthbank --day [date]` prints a day as it is stored. Use when the user says "ingest", "ingest my health data", "pull the data from the phone", "sync the watch data", "log today's food from the chat", "healthbank".
---

# Healthbank

Healthbank keeps the user's health data in one encrypted database. The
`healthbank` command is the only way in and out of it: never open the files
in `~/.local/share/healthbank` yourself.

Health data is the most private data there is. For everything below:

- A value never goes into the arguments of a command, a file name, a commit,
  a memory or a note. An entry reaches `healthbank add` on standard input
  (`--file -`).
- What is read from the phone stays in the folder `phone` keeps (in memory,
  open to the user only). Write nothing of it anywhere else, and end every
  run with `phone clean`, also a run that failed.
- Nothing is sent to any service. The only reader of an entry is the one the
  user chose in Healthbank (`healthbank reader`).

`phone` is the program next to this file. Call it by its full path.

## `/healthbank` and `/healthbank --day [date]`

Run `healthbank day [--day <date>]` and give the user the day as it is
stored: category, record (kind, time, source), fields.

## `/healthbank --sources`

The list of what to read is the user's own:
`~/.config/healthbank/ingest.md`. Show it. When there is none, run
`phone check`, list the installed apps that hold health data
(`adb shell pm list packages`), ask the user which to read and what each one
holds, and write the file in this shape:

```markdown
adb: ~/path/to/adb            (only when adb is not on the PATH)

## Name of the app
- package: `com.example.health`
- source: the device the values come from, lower case, as Healthbank is to name it
- read: what to collect, and where in the app it is
- notes: anything learned on an earlier run (a card that moves, a link that opens a tracker)
```

After a run that taught you something about an app (a screen that moved, a
link that works, a value the app does not show), add it to the `notes` of
that app, without any value.

## `/healthbank --ingest [source ...] [--day <date>]`

With no source, every app of the list; a source is the name of one. The day
is today unless given. Do the whole run without asking: the user has asked
for it by calling the command.

### 1. Before

1. `phone check`. It says what is wrong when the phone does not answer or is
   locked; tell the user that one thing and stop. Use the phone's local date
   as "today".
2. `healthbank day` for the day, and `healthbank metrics --all`. What is
   already stored is not stored again; a day total that grew is.

### 2. Collect

For each app: `phone open <package>`, then read it tracker by tracker.

- `phone page` reads a screen top to bottom. Charts say their values in the
  bracketed descriptions; when a value is drawn only, `phone shot <name>`
  and look at the picture.
- Go into every tracker the app has, not only the cards on its home screen:
  day totals, each workout or session on its own, sleep with its stages and
  what was measured during it, heart, blood pressure, body composition,
  stress, scores, and whatever else that app keeps. Each tracker opens on
  some day: check it shows the day you want before reading.
- A card that will not open (it moved, a tab row scrolled away) has a
  direct link more often than not: `phone link <package> <url>`. Note the
  ones that work in the list of sources.
- A food log in a chat: read the last complete log of the day (items with
  amounts, calories, protein, carbs, fat, and the totals) and the time of
  the message. A total that covers only part of the day is not a total.
- A result in words (a screening that found or did not find something) is
  read from the visible text and confirmed with `phone shot`: descriptions
  can hold the text of the other outcome.
- Take what the app shows. A value it does not show is reported as not
  stored, never worked out.
- Leave the app as it was: no settings, no measuring, no deleting, no
  sending. In a chat, type nothing.

### 3. Store

One entry for each thing that was measured, with the time it was measured:

```bash
healthbank add --time <when> --file - <<'EOF'
<App>, <what> from the <device>: ...
EOF
```

- `<when>` is `HH:MM` for today or `2026-03-01T08:30`. A total of a whole
  day gets the time it was read at (the app's last sync); for a past day,
  `T23:59`.
- Say in the text where the values come from, the same way every day (the
  `source` of the list), so a day total replaces the earlier one of the same
  source instead of standing beside it.
- Say "totals for today" or "whole day" for day totals, and enter them after
  the single workouts and meals of that day, so nothing is counted twice.
- One entry for each workout, each blood pressure measurement, each
  weigh-in, the night's sleep, the day's food log. Two devices that measured
  the same thing are two entries with two sources.
- An average over a workout or a night is not a measurement at a moment.
  Name it as what it is ("workout average heart rate, a field of the
  workout") or it is filed as a plain pulse and bends the day's average.
- Use the names of `healthbank metrics --all` for what the catalog has; a
  value it has no measure for is named plainly and becomes a new measure.

`healthbank add` prints what was read from the entry. Check each against
what you entered: a wrong value is put right with `healthbank edit`, a wrong
filing by `healthbank delete <entry>` and a clearer entry.

### 4. After

1. `healthbank day` for every day you added to: each record under its kind,
   with its source, and the day totals equal to what the app shows.
2. `phone home`, then `phone clean`.
3. Report: what was stored, by kind; what was not, and why (the app does not
   show it, it covers part of the day); what was changed on earlier days.
   When asked for the data, give the day as it is stored.
