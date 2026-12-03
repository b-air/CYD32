# Navigation (`v0.2.0-test7`)

Both targets share one screen tree (`src/ui_common.cpp`). SONAR is the home
screen (`ui::HOME`).

## Tabs and menu

The 4 tabs are **SONAR / DASH / CREA / MENU** (curved band on the StopWatch,
bottom row on the CYD). DASH opens the dashboard (COUNTERS).

MENU has the same 7 entries on both targets:

| # | Entry | Opens |
|---|---|---|
| 1 | SONAR | sonar (RSSI distance, indicative angle, 7 modes) |
| 2 | COUNTERS | the dashboard (below) |
| 3 | WARDRIVE | StopWatch: RAM-only log. CYD: microSD export (phase 3, info screen) |
| 4 | CREATURE | the creature (same as the CREA tab) |
| 5 | BEEP | toggles the proximity beep; the entry shows BEEP ON / BEEP OFF |
| 6 | PRESENCE | presence screen (below); not a sonar mode |
| 7 | OTA | LAN update: hold the button 3 s to open a session |

StopWatch: seven sectors around a hub, SONAR centred at the top, then clockwise.
CYD: 2 columns of buttons. ABOUT (licence, version, source, radio, Wi-Fi status,
free RAM) is reached from the dashboard (StopWatch: the hub of the COUNTERS
page or KEYB there; CYD: the ABOUT button at the top right of DASH).

Both boards say **2,4 GHz seulement**. Beacons are noted only on channels 1–14.
There is no 5 GHz or 6 GHz radio on these two targets.

## Sonar modes

The sonar shows one category at a time. The mode only changes what is drawn
(and what the beep follows); the radios always receive everything.

| Mode | Shows |
|---|---|
| ALL | every visible device |
| WIFI | Wi-Fi access points only (a probe request, often a phone, stays in ALL) |
| BLE | BLE devices |
| RID | Remote ID drones |
| FLOCK | devices with the FLOCK badge |
| TRK | devices with the TRK badge |
| META | devices with the META badge |

- Touch, both targets: swipe left on the scope = next mode, swipe right =
  previous mode (wraps around). A tap (no swipe) on a contact opens DEVICE
  DETAIL, as before.
- CYD: a pill under the scope sets that mode directly (ALL WIFI BLE RID FLOCK
  TRK META).
- StopWatch: a tap on the MODE arc at the right rim (about bearing 90–128,
  outside the scope) is the next mode. Short A and short B do not change the
  mode (short A still steps the contact, short B still opens it). Long A is
  back and long B is home, as on the other screens.
- The current mode is shown on the HUD: `MODE` / `ALL` at the top left on the
  CYD, `< ALL >` under the title on the StopWatch. When the beep is on, `BEEP`
  (CYD, top right) or `BEEP ON` (StopWatch, lower left) is shown as well.
- An attention line sits above the scope: the strongest TRK, FLOCK or Remote ID
  contact, or the exact text `rien de notable`. With several notables it steps
  to the next about every 4 seconds. On the CYD the CLOSE ring pulses while a
  notable is showing, because that board has no speaker. The StopWatch does
  not pulse that ring for the attention line.
- The mode resets to ALL at each boot.

## Proximity beep

MENU > BEEP toggles it (off at boot). While it is on, the board beeps faster as
the followed device gets closer:

- followed device: the pinned contact (TRACK on DETAIL, A short on the
  StopWatch SONAR) if it is still visible and eligible, otherwise the strongest
  eligible non-drone device in the current sonar mode. A low-confidence FLOCK
  or TRK contact is eligible only while it is the pinned one. A SKIM contact
  never beeps, even when pinned;
- below -50 dBm (outside the CLOSE ring): silent; -50 dBm: one beep per
  second; -42 dBm (VERY CLOSE) and above: one beep every 150 ms; linear in
  between (`include/prox_beep.h`); 2.5 kHz, 30 ms;
- CYD: a small passive speaker or buzzer on the `SPEAK` connector (GPIO 26);
  the board has no speaker of its own. StopWatch: the built-in speaker.
- The speaker is powered only while BEEP is on (CYD: the LEDC channel is
  attached only then; StopWatch: `M5.Speaker` is started and stopped). Update
  mode switches the beep off.

## StopWatch keys

| Key | Action |
|---|---|
| A short | next item on the screen (next contact clockwise on SONAR, next sector on MENU, next row on lists then the next dashboard page, next device on DETAIL); on CREATURE, toggle the focus between PET and FEED |
| B short | select / open detail (SONAR: DEVICE DETAIL of the selected contact; MENU: open; lists: detail; DETAIL: TRACK; CREATURE: run the focused PET or FEED; COUNTERS page: ABOUT) |
| A long (0.5 s) | back (one step of the back stack, then SONAR), including on SONAR |
| B long (0.5 s) | SONAR home, back stack cleared, including on SONAR |
| A + B held | MENU (unchanged) |

The captions stay at 310 deg (A) and 050 deg (B): "NEXT" and "SELECT", except on
CREATURE where they read "PET/FEED" and "OK". On CREATURE the focused button is
a G4 fill with "B OK" above it. Short A moves that focus and short B confirms
it. Long presses are unchanged. Touch on a PET or FEED button still runs that
action. Touch works everywhere. A short press on SONAR pins the next contact
(like TRACK on DETAIL). On MENU > OTA the session opens only with a 3 s touch
hold on the on-screen button (KEYB does not open it). On the running session
screen, a long A press closes the session (like the Close button). During boot
the keys are ignored.

## Dashboard (DASH)

The dashboard shows display state only; nothing in it changes what the radios
receive. Lists use the first hex digits of the per-boot salted device ID (the
same ID as DEVICE DETAIL), the smoothed dBm, the channel for Wi-Fi and the
badges (RND = random address). Lists are strongest first; LOG is the first
sighting (uptime mm:ss) of each drone or badged device, newest first (24
entries kept in RAM).

Views: **WIFI** (access points), **BLE**, **RID** (each row says `trame RID`;
there is no map until a position is decoded, and this firmware does not decode
one), **TAGGED** (TRK, META or FLOCK, drones excluded), **LOG**, **SKIM**.

SKIM is a queue inside DASH, not a seventh sonar mode. A BLE name already
received, of the serial-module kind listed in [SIGNATURES.md](SIGNATURES.md),
or UUID 0x1101 already present in that advertisement, enters the queue with
the text `à regarder, pas une preuve`. It does not beep. No Bluetooth inquiry
is started. An overlay with no radio, or a cellular skimmer, stays invisible.
FLOCK and TRK rows show high or low confidence (`HAUTE` / `BASSE`).

- CYD, one screen: a two-line summary (W / B / RID / TRK / META / FLK counts,
  devices in the last 3 minutes and in 24 h), the ABOUT button, a 6-button
  view bar (WIFI / BLE / RID / TAGGED / LOG / SKIM) and up to 9 rows. Tap a row:
  DEVICE DETAIL (a LOG row opens only if that device is still listed).
- StopWatch, 7 pages: COUNTERS (Wi-Fi / BLE / RID gauges, TRK / META / FLOCK
  counts, 3 min and 24 h totals, ABOUT hub), then WIFI, BLE, RID, TAGGED, LOG
  and SKIM (7 rows each). Swipe left / right = next / previous page; tap the
  title = next page; tap a row = DEVICE DETAIL. Keys: see above.

The sonar modes and the dashboard views are the only category selectors:
there is no separate tracker or drone screen.

## PRESENCE

MENU > PRESENCE opens its own screen. It is not a sonar mode. The radio locks
to the strongest beacon on a 2.4 GHz channel (1–14) and reads CSI from OFDM
frames already in the air (promiscuous, HT-LTF only). No association, no ping,
no transmit. The banner is exactly `CALME`, `MOUVEMENT` or
`PAS ASSEZ DE TRAMES`. About 15 seconds still learns an empty room before
movement is called. Touch stays available (BACK, and on the StopWatch long A
goes back). The CYD has no PSRAM: sonar and BLE stop while the screen is open,
NimBLE is released before the small CSI summary is allocated, and the board
does not reboot if the largest free block is already enough. The ring pulses
on `MOUVEMENT` (no speaker). The StopWatch has PSRAM but still stops the
Bluetooth scan so the channel stays fixed; the speaker sounds on `MOUVEMENT`
only when BEEP is already armed.

## Creature

- **PET**: the creature "forgets" the 25 oldest devices of its 3-minute window
  (`kPetForget`, `include/creature_rules.h`), so it may shrink; +1 XP. A
  forgotten device that is still around counts again at its next packet.
  It never goes back to an egg. The screen shows `FORGOT n` for 1.5 s.
- **FEED**: a small home-made drone (drawn with lines and circles, spinning
  rotors) flies into the creature's mouth, which chomps it with a few crumbs;
  +2 XP.
- The four sizes are drawn larger than before: zoom 1.125 / 1.375 / 1.625 /
  1.875 on the CYD and 1.0 / 1.17 / 1.33 / 1.5 on the StopWatch (base sprite
  64 px on the CYD, 192 px on the StopWatch).
