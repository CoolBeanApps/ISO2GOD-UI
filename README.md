# ISO2GOD + UI

ISO2GOD + UI is a Linux desktop app for converting Xbox 360 and original Xbox game ISOs into Games on Demand content. The application and packages use the name ISO2GOD Desktop.

## Upstream attribution

The desktop app uses a modified copy of [iso2god-rs](https://github.com/iliazeus/iso2god-rs), the command-line converter by Ilia Pozdnyakov. The bundled engine is based on the 1.8.1 source archive, whose internal version is 1.8.0. Its original copyright and MIT license are in [engine/LICENSE](engine/LICENSE). Dependency notices are in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

## Install

**Ubuntu, Linux Mint or Debian:** open `ISO2GOD-Desktop_1.0.1_amd64.deb` with your software/package installer, install it, then launch **ISO2GOD Desktop** from Applications. If your desktop does not provide a package installer, use:

```sh
sudo apt install ./ISO2GOD-Desktop_1.0.1_amd64.deb
```

**Portable:** extract `ISO2GOD-Desktop_1.0.1_Linux-x86_64.tar.gz`, open the extracted folder, and double-click `iso2god-desktop`. Keep it beside `iso2god-engine`. If your file manager requires permission, open Properties → Permissions and allow the file to run as a program. You can also launch `./iso2god-desktop` from that folder.

The downloads are for **64-bit Intel/AMD Linux**, with glibc 2.34 or newer and GTK 3.22 or newer. Ubuntu 22.04+, Mint 21+, and Debian 12+ meet these version requirements. The Debian installer declares runtime dependencies. The portable version uses your desktop's GTK installation. ARM and 32-bit binaries are not included. No Rust, Python, Wine, web browser, or internet connection is needed to run the app.

## Convert a game

1. Click **Select ISO** and choose a game ISO.
2. Click **Output folder** and select a destination with enough free space.
3. Click **Convert to GOD**.
4. When complete, click **Open output folder**.

You can also drop a single ISO or folder onto the window. Conversion options let you override the game title, disable end trimming, and set worker threads. One thread is the default. The app remembers the output folder and conversion settings.

Progress follows completed data parts, then final hashing and package creation. It can stay at the same percentage while a large part is being written. **Cancel** stops the converter and removes that job's temporary files. **Conversion details** shows the engine output, and **Save log** exports it.

The original ISO is read only. Every successful conversion creates a separate `<ISO name>-GOD` folder. Repeated conversions use numbered folders. The app checks game metadata and available space before writing, writes to a private staging folder, then publishes the finished folder without replacing existing content. If power is lost or the entire app is forcibly killed, an unfinished hidden `.iso2god-*` folder may remain in the destination. After confirming no conversion is running, that partial folder can be deleted.

## Output structure

For an Xbox 360 game, the resulting folder contains:

```text
<ISO name>-GOD/<TITLE_ID>/00007000/<MEDIA_ID>
<ISO name>-GOD/<TITLE_ID>/00007000/<MEDIA_ID>.data/Data0000
```

Large games contain additional `Data0001`, `Data0002`, and subsequent parts. Original Xbox games use the converter's `00005000` layout. This is a folder-based GOD package, not a single `.god` file. The selected destination is a local or mounted folder; FTP transfer is outside this app's scope.

## Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| Ctrl+O | Select ISO |
| Ctrl+Shift+O | Select output folder |
| Ctrl+Enter | Start conversion |
| Esc | Cancel a running conversion |

## Verification and limits

Tested on Linux x86_64 with synthetic, non-runnable XDVDFS images. Checks include Xbox 360 and original Xbox metadata, XGD2 partition offsets, two-part output with parallel workers, package and block SHA-1 hashes, custom titles, source preservation, safe repeated conversion, invalid input, low disk space, cancellation, and failure cleanup. A fixture's complete output matches the original uploaded converter byte for byte. Regression checks also cover unused directory bytes that reproduce the old end-of-file error, zero-length files before the executable, entries in another directory sector, a directory ending at the ISO boundary, invalid pointers, truncated file data, and cyclic entries/directories. No retail game image or physical Xbox 360 playback test was available. This update has not been verified against the reported World at War ISO.

The GOD part writer and hashing are retained from the supplied converter. Version 1.0.1 reads the ISO directory as a tree of linked entries, ignores unused directory bytes, supports zero-length files, and validates entry pointers and file bounds. Directory tables are included when calculating the end-trim boundary. Metadata errors report the directory, entry, and sector where possible. The generic Windows/thread advisory was removed. The preflight reports expected output bytes and rejects an empty data volume. The GUI uses staging to protect existing content. Filesystem compatibility, console setup, and copying the output to a console are separate from conversion.

## Build from source

Install GCC, Python 3 (build scripts only), pkg-config, GTK 3 development headers, and Rust 1.85.1 or newer. On Ubuntu/Debian, GTK build dependencies are available through `build-essential pkg-config libgtk-3-dev`.

```sh
python3 build.py
python3 tests/test_conversion.py
./build/iso2god-desktop
```

`python3 package.py` creates the Debian installer, portable archive, and source archive. `dpkg-deb` is required for the Debian package. The app source and bundled iso2god-rs source use the MIT license. See `LICENSE`, `engine/LICENSE`, and `THIRD-PARTY-NOTICES.txt`.
