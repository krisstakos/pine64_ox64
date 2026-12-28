# AGENTS.md

Instructions for AI coding agents, and a short setup guide for people.
This repository is a Linux development environment for the Pine64 Ox64
(Bouffalo Lab BL808, RISC-V). Everything goes through `./ox64`: builds run in
Docker, only serial-port and SD card access runs on the host.

Read next, as needed: [DEVELOPMENT.md](DEVELOPMENT.md) (kernel workflow, notes
per driver), [TESTING.md](TESTING.md) (wiring, bring-up, board tests),
[board README](scripts/rootfs-overlay/root/README.md) (using the board).

## Replace these for your setup

Nothing here needs an edit to a tracked file. Private values go in `local/`,
which git ignores.

| What | Where to set it | Default |
|---|---|---|
| Flashing serial port | `OX64_PORT`, or `./ox64 flash <port>` | `/dev/ttyUSB0` |
| Flashing tool | `FLASHER=blflash`, `blisp` or `iot` (`iot` for a Pico UART bridge) | `blflash` |
| Flashing speed | `BAUD` | `2000000`; `460800` with `iot` |
| Console serial port and speed | `./ox64 console <port> [baud]` | `OX64_PORT`, `115200` |
| SD card device | argument of `sdcard`, `sd-kernel`, `sd-rootfs` | none, always ask |
| Board address (SSH) | `OX64_HOST`, or one line in `local/board-host` | none |
| Board root password | `SSHPASS` in the environment; unset means SSH keys | none |
| Kernel tree to build | `KTREE=linux-<topic>`, or one line in `local/ktree` | `linux` |
| Linux console speed in the DTB | `CONSOLE_BAUD` for `./ox64 kernel build` | `2000000`; `all` and `pkg` use `115200` |
| Wi-Fi, root password, SSH host key | files in `local/rootfs-overlay/` | none |

Ask the user for the ports, the SD card device and the board address. Don't
guess them: `/dev/ttyUSB0`, `/dev/ttyACM0` and `/dev/sdX` in the docs are
examples, and a board's DHCP address can change.

### Files in `local/`

`local/rootfs-overlay/` is copied over the root filesystem by
`./ox64 buildroot`. Keep directories at mode 755 and secret files at 600.

```bash
mkdir -p local/rootfs-overlay/etc && chmod 700 local
echo '<board address>' > local/board-host
```

Wi-Fi: `local/rootfs-overlay/etc/wpa-sae.conf`, read at boot in the default
`wifi` mode. The stock firmware needs an access point that offers WPA3.

```
ctrl_interface=/var/run/wpa_supplicant
network={
  ssid="<your network>"
  key_mgmt=SAE
  ieee80211w=1
  sae_password="<your password>"
}
```

Root password: images have none by default. SSH needs either a password or a
key. After a first `./ox64 buildroot`, this asks for one and stores its hash;
then build again:

```bash
sed "s|^root:[^:]*:|root:$(openssl passwd -6):|" out/buildroot/target/etc/shadow \
    > local/rootfs-overlay/etc/shadow
chmod 600 local/rootfs-overlay/etc/*
```

## What is in git, and what is not

Everything needed to build the image is in git or is downloaded at a pinned
version. Ignored on purpose:

| Path | Why |
|---|---|
| `src/` | Downloaded sources: Linux, Buildroot, vendor SDKs. They have their own git repositories. `./ox64 fetch` recreates them |
| `out/`, `cache/`, `tools/bin/` | Build results and download caches, tens of GB |
| `local/` | Passwords, keys and settings of this machine |
| `*.log`, `/.cline/`, `/tmp/`, `/todo`, `/additions` | Serial logs (they contain Wi-Fi passwords), scratch files, personal notes |

Our kernel work is in git: `kernel/ox64-kernel.bundle` holds every `ox64/*`
branch with its history, on top of one mainline commit (`LINUX_BASE` in
`scripts/versions.sh`). `./ox64 fetch` unpacks it into `src/linux`:

- `ox64/integration`: mainline plus every driver. Builds use this one.
- `ox64/<driver>`: one branch per driver, for further work on it.
  `./ox64 kernel list` shows them.

A commit in `src/linux` is **not** in this repository until you run
`./ox64 kernel bundle` and commit the bundle here.

## Commands

Host: x86-64 Linux with Docker, `picocom`, `rsync` and `sudo`; `sshpass` only
for password SSH. Be in the `dialout` group for serial ports. Allow about
35 GB of disk and an hour or more for the first build.

```bash
./ox64 help                  # all commands
./ox64 kernel help           # kernel and topic-branch commands
./ox64 shell                 # shell in the container, repository at /work
./ox64 run <cmd>             # one command in the container
```

Scripts that mention `/work` run inside the container. Start them with
`./ox64 run`, not directly.

### Build

```bash
./ox64 all                   # everything, every driver included
```

| Result | Goes to |
|---|---|
| `out/images/sdcard.img` | the SD card: kernel, root filesystem, radio firmware |
| `out/images/bl808-firmware.bin`, `out/firmware/*.bin` | the SPI flash: OpenSBI + U-Boot, M0/D0 boot firmware |

`RADIO=0` skips the Bluetooth and combined firmware. `LINUX_SHALLOW=1` avoids
downloading the kernel's whole history. Later runs rebuild only what changed.
The single steps are in [DEVELOPMENT.md](DEVELOPMENT.md#quick-start).

### Change a driver

```bash
./ox64 kernel worktree spi-bflb                  # ox64/spi-bflb -> src/linux-spi-bflb
#   edit and commit there
KTREE=linux-spi-bflb ./ox64 kernel config        # lists options this branch lacks: normal
KTREE=linux-spi-bflb ./ox64 kernel build         # compile check of the topic alone
./ox64 kernel integrate                          # merge it into ox64/integration
./ox64 all                                       # image with the change
./ox64 kernel bundle                             # put the branches into this repository
```

- A single topic may not boot: it lacks the drivers of the other topics.
- `integrate` works in the tree that has `ox64/integration` checked out: set
  `KTREE` if that isn't `src/linux`.
- New driver: `./ox64 kernel new-topic <name>`, and add its options to
  `scripts/kernel-ox64.config`. `./ox64 kernel config` lists the options that
  Kconfig dropped. On `ox64/integration` that list must be empty: a driver
  missing from the image is otherwise easy to overlook.

### Put it on the board

These need the hardware and a person. `sdcard`, `sd-kernel` and `sd-rootfs`
use `sudo` and ask for confirmation.

```bash
./ox64 flash <port>                             # hold BOOT while powering on
SET=prebuilt ./ox64 flash <port>                # the 2023 release instead of your build
./ox64 sdcard out/images/sdcard.img /dev/sdX    # ERASES the device
./ox64 sd-kernel /dev/sdX                       # only the kernel
```

### Watch and use the board

Flashing and the console use different pins; [TESTING.md](TESTING.md) has the
wiring.

```bash
./ox64 console <port>                    # our images: 115200
./ox64 console <port> 2000000            # the prebuilt release
picocom -b 115200 -g boot.log <port>     # with a log file
```

OpenSBI and U-Boot always print at 2000000, which looks like garbage at 115200.

Add a package or kernel module to a running board over SSH:

```bash
./ox64 pkg search <term>
./ox64 pkg install -n <package>      # build and show the changes, send nothing
./ox64 pkg install <package> [CONFIG_X=m] [--kernel]
```

This also adds the package to `scripts/buildroot-pkg.config` or
`scripts/kernel-pkg.config`.

### Radio firmware

`./ox64 all` builds it. On its own:

```bash
./ox64 run scripts/bt-fw.sh                  # Bluetooth
./ox64 run scripts/radio-coex-fw.sh net      # Wi-Fi + Bluetooth
./ox64 buildroot                             # put it in the image
```

Both use the Zephyr workspace in `cache/zephyr`, which the first run sets up.
The stock Wi-Fi firmware is a closed Bouffalo Lab binary; `./ox64 fetch`
downloads it.

## Checking your work

There is no test suite that runs without the board.

- Shell scripts: `bash -n <script>`, and run the command's `help`.
- Kernel: `./ox64 kernel build` without new warnings, then
  `./ox64 kernel checkpatch <topic>` and `./ox64 kernel check`.
- Drivers: the board tests in [TESTING.md](TESTING.md). The scripts are in
  `scripts/board/`, and in `/root/tests` on the board.

Say what you ran. "Builds clean" and "tested on the board" are different
claims, and the docs keep them apart.

## Rules

**Git**
- One topic branch per feature: `ox64/<topic>` in the kernel, `env/<topic>`
  here. Merge into `ox64/integration` or `env/integration`; don't develop there.
- For parallel work, use one git worktree per topic
  (`./ox64 kernel worktree <topic>`). Never switch branches in a checkout that
  someone else is using.
- Agents must not add `Signed-off-by` to kernel commits, so don't use
  `git commit -s` even where DEVELOPMENT.md shows it. Only a person can sign
  off, after review. The kernel's `Documentation/process/coding-assistants.rst`
  has the rules.

**Private data**
- Never commit anything from `local/`, or passwords, network names, MAC or IP
  addresses, or paths from your machine. Read `git diff --cached` first.
- Serial logs such as `boot.log` can contain Wi-Fi passwords. Keep them out of
  commits, issues and chat.
- Images and `rootfs.*` in `out/images/` contain everything from
  `local/rootfs-overlay/`. Don't share them. To make one that you can share,
  move that directory away and also run
  `./ox64 br clean` before `./ox64 buildroot`, because old files stay in the
  build tree.

**Hardware**
- Never write to a block device that the user hasn't named in this session.
  Check it with `lsblk` first.
- Ask before flashing. Keep a working image to go back to.
- Before replacing `/boot/Image` or the DTB on the board, keep a copy there.
- Don't run `e2fsck` on the board's mounted root filesystem, not even with
  `-n`. Repair the card in another computer.
- Keep jumpers off header pin 37 (3V3_EN).
- Watch the serial console while debugging. SSH drops whenever the radio
  switches mode or the kernel hangs, and the console shows why.
