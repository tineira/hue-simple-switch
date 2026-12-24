# hue-simple-switch

Wi-Fi wall switch firmware for Seeed XIAO ESP32-C6. Calls the Philips Hue local API. Not Zigbee.

## Contract

This firmware is one of several switches for one console. The console repo [`hue-switch-console`](https://github.com/tineira/hue-switch-console) owns the contract. Local checkout paths on the maintainer's machine are in `AGENTS.local.md` (gitignored) when it exists; read it to find the sibling repos.

- `docs/device-api.md`: endpoints, auth, payloads, error codes. Authoritative.
- `docs/usb-protocol.md`: the USB side (Improv, `HUESET`, `HUEGET`, `HUEPAIR`, `HUECLR`, `HUEBOOT`, `HUEPUB`, `HUENET`), the NVS the console writes, flashing. `usb.h` implements it.
- `docs/definitions.md`: product model (recipes, channels, pages).
- `docs/changelog.md`: the console's own release notes. This firmware's notes live in this repo's `CHANGELOG.md`.
- `CHANGELOG.md` (this repo): the release notes CI uploads. A bullet that starts with `Important: ` is shown first on the console's Setup before an update; use it only for something the person must know or do around the update (console `README.md`, "Firmware release pipeline").
- Cross-repo contract changes are proposed as a "Contract change" issue in the console repo; this repo's part is an issue here.

Rules:

- Do not change what this firmware sends to or expects from the console (endpoints, JSON fields, error handling, NVS keys the console writes over USB) unless the console's contract docs or an approved "Contract change" issue in the console repo say so. If the work needs a protocol change, stop and propose it for the console repo; do not invent it here.
- When working from a contract change, do only this repo's issue. The console ships first and stays backward compatible, so boards already on the wall keep working.
- Read the console docs from its checkout (or GitHub); do not copy them into this tree.
- The other switch firmwares (`hue-round-switch`, `hue-simple-switch`, and any later ones) implement the same contract. Do not edit them from this repo. If behavior both should share differs, say so.

## Parallel sessions

Several Claude sessions can work in this repo at once, and they share the checkout in the sketchbook. A branch switch there moves every session's work onto that branch.

- Before every commit, run `git branch --show-current` and confirm it is the branch you mean.
- Do not switch branches, reset or stash in the shared checkout. Do work on another branch in its own worktree, with the folder named like the sketch so arduino-cli still compiles: `git worktree add ../worktrees/<branch>/hue-simple-switch -b <branch> origin/main`. Remove it with `git worktree remove` once the branch is merged.
- If you find commits on your branch that are not yours, do not push it. Tell the user.

## Hardware

- Board: Seeed Studio XIAO ESP32-C6
- Arduino IDE board name: `XIAO_ESP32C6`
- FQBN: `esp32:esp32:XIAO_ESP32C6`
- Core: Arduino-ESP32 **3.3.12** (pinned by the `sketch.yaml` profile)
- Flash: 4 MB, `partitions.csv` = **min_spiffs** (~1.9 MB APP × 2 OTA, 128 KB SPIFFS). Not Zigbee. Not default 1.2 MB.
- USB CDC on boot: Enabled (default for this board)

This sketch lives in the Arduino IDE sketchbook (`arduino-cli config get directories.user`). The sketchbook folder itself is **not** a git repo.

## Secrets

- `config.h` (gitignored) holds only `SERIAL_DEBUG`. No Wi-Fi, console URL, or token is compiled in, in dev or product. Wi-Fi networks are NVS `wifi` (since 0.9.0: Improv for the primary, `HUENET` for the secondary and backup over USB, sealed changes from the console poll; the Wi-Fi driver keeps no copy), token/url are NVS `console` (`HUESET`). Uploads do not erase NVS, so a board provisioned once keeps them across dev flashes.
- Bridge IP, Hue application key, and recipes are not in `config.h`. Discover / pair / NVS / console poll.
- `config.example.h` is the template that is committed.
- Never put SSID, passwords, or Hue keys in the `.ino` or in git.

If `config.h` is missing: `copy config.example.h config.h`.

## Build (arduino-cli)

Use the same Arduino15 data dir as the IDE so the 3.3.12 core is reused.

```
arduino-cli compile --profile xiao-c6 --build-property build.partitions=min_spiffs --build-property upload.maximum_size=1966080 .
arduino-cli upload  --profile xiao-c6 -p COMx .
arduino-cli monitor -p COMx -c baudrate=115200
```

Replace `COMx` with the XIAO port (`arduino-cli board list`).

`scripts/build-firmware.ps1` runs the CI compile (outputs in `build/esp32.esp32.XIAO_ESP32C6`). `scripts/remote-build.ps1` runs it on a build PC over SSH and copies the outputs back (README, "Remote build"); use it so a compile does not load this PC. It shares `D:\hue-build\install.lock` and `D:\a15h` with `hue-round-switch`'s copy of the script: keep the two scripts parallel.

Host tests: `test/host/run.sh` builds `test/host/test_parsers.cpp` with the PC's C++ compiler (`CXX`, default `g++`) against minimal stubs in `test/host/stubs` (Arduino `String`, `Stream`, a `Preferences` that never opens, NVS and FreeRTOS no-ops). They cover `json_util.h` (including `JsonDataSink`), the config parsers in `recipes.h`, the update offer parser in `ota_offer.h`, the restart and when an update may start in `restart_offer.h`, the toggle switch's event rules in `channel_input.h`, the Hue job queue rules in `hue_jobs.h` and the Wi-Fi report in `wifi_report.h`; `test_wifi.cpp` covers the Wi-Fi list, the sealed passwords and the join and roaming rules (`wifi_join.h`), and needs OpenSSL's headers; `build.yml` runs them with sanitizers inside the `compile` job. Add a case when you change a parser or those rules. Arduino does not compile `test/` (only the sketch root and `src/`).

Release: a push to `main` runs `.github/workflows/firmware.yml`. It builds with `SERIAL_DEBUG` 0 and uploads the four installer parts plus this version's `CHANGELOG.md` entry to the console (`POST <console>/api/firmware/simple`, secret `FIRMWARE_UPLOAD_TOKEN`; the console origin is the `CONSOLE_UPLOAD_URL` repository variable, default `https://hue.tineira.com`); the console serves `/install` and `/changelog` from that upload. A failed upload fails the run. Without the secret, the upstream repo fails and a fork skips the upload with a notice (README, "Build and upload from a fork"). The same version with different bins is kept as released (`409 version_exists`, a warning, normal on pushes that do not bump the version): bump `FIRMWARE_VERSION` to ship new bins. It also sends `THIRD_PARTY.json` as the release credits; that file must list the core and every library pinned in `sketch.yaml` at the same version (licenses read from each component's own files), or the run fails (`scripts/check-credits.py`, which `build.yml` also runs on every pull request). The console still owns the contract docs; see its `README.md`, "Firmware release pipeline". Pushes that change only docs or the board design (`*.md`, `docs/`, `hardware/`) do not run it, except `CHANGELOG.md`, which re-sends the notes. To skip any other push, put `[skip ci]` in its commit message. The tag counts anywhere in the message, body included: never write it out unless you mean it (describe it as "the skip tag").

Changelog: when `FIRMWARE_VERSION` changes, add a `### X.Y.Z — YYYY-MM-DD` heading at the top of this repo's `CHANGELOG.md` in the same commit (not in the console's `docs/changelog.md`). CI sends that entry as the release notes. Write each bullet as what changed for the person using the switch (what they see or can now do), not how the code changed: no function names, macros, USB command names, NVS keys, or GPIO numbers. Example: "The switch remembers the Wi-Fi network you saved during setup after it restarts." Not: "Reconnect stored Wi-Fi through the Arduino STA API."

## Arduino IDE 2.3.10

- File → Open this folder (`hue-simple-switch.ino`)
- Board: `XIAO_ESP32C6` (esp32)
- Partition: sketch `partitions.csv` (min_spiffs). Do not use Zigbee.
- Libraries: ESP32 core only (`WiFi`, `HTTPClient`, `ESPmDNS`, `Preferences`)

## Product

- `product`: always `"simple"` on `POST /api/device/register` (plus GPIO `channels[]`, `source: xiao`)
- Channels: `boot` GPIO9 momentary (short = recipe, hold 3 s = Hue re-pair); `d0`–`d5` GPIO 0/1/2/21/22/23 (since 0.5.0; older firmware has `d0`–`d2`). The console picks each kind; on the old payload (no `channels[]`) `d0`–`d2` default to maintained (`on` / `off` / `double_click`) and `d3`–`d5` do nothing. At most 7 channels and 21 recipes (`kMaxRecipes`)
- USB commands (ASCII lines of at most 320 bytes, besides Improv; a longer line answers `HUEERR long`): `HUESET`, `HUEGET`, `HUEPAIR`, `HUECLR`, `HUEPUB` (the Wi-Fi public key, since 0.9.0), `HUENET` (the secondary or backup network, since 0.9.0), `HUEBOOT` (answers `HUEOK boot`, then restarts into the ROM bootloader so Devices can flash without the BOOT button; RESET is still pressed once after the write). Anything else answers `HUEERR unknown`. Contract: the console's `docs/usb-protocol.md`
- Console: URL + token from NVS `console` (`HUESET` over USB). Register + `GET /api/device/config`. Poll at boot, then as often as the console says (`X-Poll-Sec`, clamped 30 s to 1 h); without it, ~1 min if no recipes and 1 h if any (console `docs/device-api.md`, `X-Poll-Sec`). GPIO loop never waits on that HTTP (console FreeRTOS task)
- Wi-Fi report (since 0.10.0; console `docs/device-api.md`, "Wi-Fi report"): every config poll sends `rssi` (only while joined), `wifi_drops`, `wifi_reason` (after the first drop) and `uptime` in minutes (`wifi_report.h`). A drop is a working link that ends without the switch leaving on purpose; failed join attempts never count
- Time on each access point (since 0.11.0; contract tineira/hue-switch-console#124, `wifi_report.h`): every config poll also sends `boot`, `ap` (only while joined), `aps` and `no_wifi`, totals since the start in whole seconds. `HUECLR` resets them with a new `boot`. Only the last three bytes of a BSSID are stored, sent or logged
- Roaming (`wifi_join.h`, values in `wifi_cfg.h`): on a smoothed signal below -70 dBm the switch looks after 3 minutes, doubling to 15, and moves for 6 dB seen in three scans in a row (two for 10 dB). A refusal puts an access point last for 5 minutes only, counted while on a home network (since 0.12.0: on the backup or offline it lasts, so the tries reach the weaker access points; a count goes at most one past the lowest of the others in sight); a failed move keeps it out of moves for 15 minutes or more. A gesture's request with no answer from the Bridge looks at once at a poor signal. Scans and moves stay behind input, the switch's own requests, an update download and (10 minutes at most) its confirmation; a gesture posted during a move waits for the link (`gWifiMoving`)
- Hue gestures: the GPIO loop only posts (channel, event); the Hue worker task (`hue_worker.h`) looks up the recipe and calls the Bridge. One short queue per channel, served round-robin; queue rules are in that file's header
- Update over Wi-Fi (since 0.6.0; wire: console `docs/device-api.md`, design history: console `docs/archive/specs/ota.md`): every poll sends `firmware=`, and `ota_error=` once after a failed attempt. `ota` in any `200` (read before the rev check) is applied from that poll only (`ota.h`): download after the poll's connection closes (sequential, never beside a second console TLS session), stream into the inactive slot with sha256, check size and hash before `Update.end()`, never erase NVS. `verifyRollbackLater()` returns true; the image confirms itself after the first `200`/`204`. NVS `ota` (firmware-owned): `try` marks an install until it confirms, so a rollback reports `boot` once; `dl` marks a download in progress, so one cut off by a restart reports `size` at the next boot (since 0.6.1)
- Restart from the console (since 0.12.0; contract tineira/hue-switch-console#125, `restart_offer.h`): a poll's `200` may carry `restart` with the `boot` that poll sent. The console task hands it to the loop after the poll's work is saved; the loop restarts (`restartTick`) once no press (one that lasts over 60 s is a stuck contact and no longer counts, except on BOOT), Bridge request, console request, pairing, USB setup, scan or move is under way, and only while `boot` is still this start's. With `ota` in the same answer it is dropped only when that update was started now; one held back after a failure does not stop it. The next accepted poll without it withdraws it
- Last **good** Hue snapshot wins: do not POST empty `[]` if a Clip stream is not 200, or one that ends before its `data[]` does (since 0.12.0, `JsonDataSink::complete()`)
- On `bridgeid` change: clear NVS recipes/`rev` **before** the next poll
- NVS `recipes` (since 0.5.0): one blob per channel, `c_<id>` (its setting and recipes in the wire shape, without scene names), a `channels` string listing those ids with the mode (`console` or `defaults`), `rev` written last, `bid`, and the scene cursors `ls_<id>`. A save drops `rev` before its first change, rewrites only the blobs that changed, erases blobs of channels that are gone, then writes `channels` and `rev`; a failed or interrupted save leaves no `rev`, so the console resends. The first boot after an update from < 0.5.0 migrates the single `jsonb` blob (parse into RAM, erase `jsonb` and `rev`, write the channel blobs, `channels`, `rev`): the 20 KB `nvs` partition cannot hold both copies of a worst-case config. Do not grow the partition (that needs a USB reflash).

## Hardware (`hardware/`)

Mains carrier board (XIAO + Hi-Link HLK-PM01 in a wall box) and its printable enclosure. See `hardware/README.md`.

The board (v2) is generated by `hardware/build.py`, then `hardware/panel.py`, with KiCad 10's Python. `hardware/schematic.py` writes the schematic (`.kicad_sch` and its PDF) and stops the build if its parts or nets differ from the board's; build.py runs it last. Its facts are in `hardware/REPORT.md`; `hardware/README.md` is the builder's page. Status: experimental, one board built and installed by the maintainer (2026-11-28). The enclosure is `hardware/enclosure/` (`enclosure.scad`, `board.scad`, `check.py`). The withdrawn first board is only in git history.

- Everything in `hardware/lib`, `hardware/panel`, `hardware/renders`, `hardware/reports`, `hardware/hue-simple-switch-mains.kicad_pcb`, `.kicad_dru`, `.kicad_sch`, `-schematic.pdf`, `.step` and the STLs is generated. Edit `hardware/build.py` (parts, placement, copper), `schematic.py` (the same parts and nets as a schematic: change both together), `pcb.py` (shared KiCad helpers and the base 6 mm rules), `footprints.py`, `silk.py`, `panel.py` (panel, BOM values and LCSC numbers), or `hardware/enclosure/*.scad`, then run `build.py` and `panel.py` (`%LOCALAPPDATA%/Programs/KiCad/10.0/bin/python.exe hardware/build.py`). Both stop on any blocking DRC error and run `proof.py`. `hue-simple-switch-mains.kicad_pro` is build.py's template (settings and net classes): keep it in git. pcbnew's Save() rewrites it with defaults before build.py writes it back, so if a run stops in between, restore it (`git checkout hardware/hue-simple-switch-mains.kicad_pro`) before the next run.
- Do not commit a regeneration that only churns ids, fills or renders: KiCad changes them on every run. Commit generated files when the board, panel or their text really changes, and compare boards without their zone fills.
- Footprints come from the manufacturer's datasheet, never from a distributor's package label (LCSC listed the 8 x 6.3 mm TDK CU3225 varistor as "3.2x2.5mm"). Parts without a matching KiCad footprint are drawn in `hardware/build.py` with `hardware/footprints.py`, with the datasheet numbers quoted there.
- JLCPCB assembly uses the 3-board panel (`hardware/panel.py`, files in `hardware/panel/`). Keep every SMD part on the top (XIAO) side. The CPL gives each part's pad centre, not the footprint origin (KiCad puts through-hole origins on pin 1).
- Keep the board's pin map equal to the firmware's (D0–D5 = GPIO 0, 1, 2, 21, 22, 23). A pin change is a firmware change first.
- Mains nets (`AC_*`, net class `Mains`) keep >= 6 mm clearance and creepage to all other copper, and >= 1 mm to the board edge and the slot (`hardware/hue-simple-switch-mains.kicad_dru`, from `pcb.py` and `build.py`). Do not relax it.
- It is an uncertified, AI-assisted mains design; keep the safety notes in `hardware/README.md` when editing it.
- The console's build guide (`/how-to`, text in `hue-switch-console/lib/how-to-build.ts`) quotes v2's input parts (1 kΩ series and 10 nF, no pull-up), the enclosure size, J2's pin map, the wire sizes and the install order, and links into `hardware/README.md` by its headings. `hue-switch-console/app/how-to/illo/parts.ts` models the v2 board (part placement from `hardware/build.py`), the tray, cap and tape (`hardware/enclosure/enclosure.scad`) and both wire runs for its pictures. A change to any of them, or to a README heading, updates those files in the same change, through the console repo.

## Code conventions

- Arduino `.ino` + small `.h` files; no PlatformIO for this project
- English everywhere: identifiers, comments, docs, specs, README, commit messages. Translate Spanish you touch
- Digital input channels: each channel has its own recipe; see hue-switch-console `docs/definitions.md` and `docs/device-api.md`
- Hue API: local HTTPS Clip v2, not the cloud
- Do not impersonate Hue accessories or use Zigbee on this sketch
- `docs/` describes how this firmware works today. No `docs/specs/`, `docs/plans/`, `docs/prototypes/` or `docs/design/`: a contract change is a console issue, other specs live in the maintainer's internal tracker, and open work is GitHub issues. `docs/archive/` is frozen history, never added to.
- Scratch notes (`docs/_audit-*.md`, `docs/_review-*.md`) are not docs. Delete them once used. Do not commit them.
