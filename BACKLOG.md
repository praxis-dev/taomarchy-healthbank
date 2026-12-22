# Backlog

## Open

- [ ] **B-001** · 2026-12-22 · Bridge Samsung Health (watch data) into Healthbank
  > any way to proggramatically bridge samsung health? watch specifically? think, no exec so far
  > record this in the backlog, decisions and execution later
  Notes: Open question (decide before any work): A, recommended: an importer on the laptop only,
  for Health Connect's scheduled export (a zip with an SQLite database, if the phone has it) and
  for Samsung Health's manual "Download personal data" export, which also loads history; or B: an
  Android companion app that reads Health Connect and sends new records to Healthbank.
  Other routes: Samsung Health Data SDK (more detail; developer mode on one's own phone needs no
  partner approval), a watch app (Samsung Health Sensor SDK or Wear OS Health Services) for live
  raw sensors only. There is no Samsung cloud API.
  Limits of Health Connect: no ECG, stress, energy score or detailed body composition; about 30
  days of history from before permission was granted; background reading needs its own permission.
  Needed in Healthbank either way: an import command, readings with source `connector:<name>`,
  and a way from phone to laptop (a file encrypted on the phone in a synced folder, or a direct
  send over one's own network).
  All of this is from memory: check it against the current documentation and the phone model
  before building. Open question: which phone model.

## Blocked

## Done
