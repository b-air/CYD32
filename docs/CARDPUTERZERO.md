# CardputerZero

The Linux port lives in [`cardputerzero/README.md`](../cardputerzero/README.md):
LVGL 9.2.2, an APPLaunch `.deb`, an unprivileged UI, and `cyd32-awus-helper`.
The ESP32 install, signing and release steps are unchanged. Follow
[INSTALL.md](INSTALL.md), [RELEASING.md](RELEASING.md) and
[SIGNATURES.md](SIGNATURES.md) for the CYD and the StopWatch.

## Install

The on-screen label is `0.3.1-cz-test2`. The Debian package is `0.3.1-3`,
which apt treats as newer than both `0.3.1` and `0.3.1-2`. This batch does
not publish a tag or a GitHub release. Install the local package:

```sh
sudo apt install ./cyd32_0.3.1-3_arm64.deb
```

The icon appears in the carousel. `Q`, or Esc on the SONAR screen, returns
there. The first install adds the installing account (or `pi`) to group
`cyd32` when that uid is at least 1000. A new login session is required
before that account can run the radio helper.

## SSH test

Do not stop LightDM and do not kill the launcher.

```sh
systemctl --user stop APPLaunch
/usr/share/APPLaunch/bin/cyd32-ui --self-test; echo "code=$?"
systemctl --user start APPLaunch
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
