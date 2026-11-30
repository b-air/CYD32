# CardputerZero

The Linux port lives in [`cardputerzero/README.md`](../cardputerzero/README.md):
LVGL 9.2.2, an APPLaunch `.deb`, an unprivileged UI, and `cyd32-awus-helper`.
The ESP32 install and release steps are unchanged. Follow
[INSTALL.md](INSTALL.md) and [RELEASING.md](RELEASING.md) for the CYD and the
StopWatch; the badge rules shared with the port are in
[SIGNATURES.md](SIGNATURES.md).

## Install

The on-screen label is `0.3.1-cz-test3`, on MENU → Info. The Debian package
is `0.3.1-4`, which apt treats as newer than `0.3.1-3`. Install the local
package, then log in again so group `audio` applies:

```sh
sudo apt install ./cyd32_0.3.1-4_arm64.deb
```

The icon appears in the carousel. `Q` returns there. Key 4 returns to the
sonar. A short Esc shows "Hold ESC to quit" and does not quit. A long Esc
is left for the launcher, which sends SIGTERM. Sound starts muted, with no
chirp. The first install adds the installing account (or `pi`) to groups
`cyd32` and `audio` when that uid is at least 1000. An upgrade adds nobody.
Group `audio` can also record from the microphone. CYD32 is receive-only
and never records. A new login session is required before that account can
run the radio helper or open `/dev/snd`. If the account was not added:

```sh
sudo usermod -a -G audio USER
```

## SSH test

Open the app from the carousel. This command only talks to the helper. It
does not open the framebuffer.

```sh
{ printf 'DETECT\nPORTS\nQUIT\n'; } | /usr/bin/time -f '%e' /usr/share/APPLaunch/bin/cyd32-awus-helper serve
```

## Update

`cyd32-update` downloads the newest `.deb`, checks `SHA256SUMS`, checks the
package name, installs it, and prints the version.

```sh
cyd32-update
```

## Remove

```sh
sudo apt remove cyd32
sudo apt purge cyd32
```

`purge` also deletes the `cyd32` system user. `remove` leaves that user.
