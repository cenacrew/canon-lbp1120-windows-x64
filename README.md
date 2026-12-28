# Canon LBP-1120 on Windows 10/11 64-bit

[Français](README.fr.md)

Unofficial printer driver for the **Canon LASER SHOT LBP-1120** (USB, CAPT v1, `VID_04A9&PID_262B`).
Canon never released a 64-bit driver for it. This project makes it print from any Windows application.

## Install

1. Plug in the printer and switch it on.
2. Download `canon-lbp1120-windows-x64.zip` from the [Releases](../../releases) page and extract it.
3. Run `install.bat` and accept the administrator prompt. Its messages are in French; answer `O` (yes) to print a test page.
4. Print to **Canon LBP-1120**.

No Internet connection and no Zadig needed. The program is not code-signed, so SmartScreen may warn you:
choose *More info*, then *Run anyway*. To remove everything, run `uninstall.bat`.

If a PDF has no *Print* entry in its right-click menu, open it and press `Ctrl+P`: the menu depends on your PDF application.

## How it works

```
Application -> Microsoft PS Class Driver -> 127.0.0.1:9100 -> lbp1120.exe (service)
            -> Ghostscript (1 bit, 600 dpi) -> libcapt -> usbprint.sys -> printer
```

- The service only listens on localhost.
- Ghostscript runs under the restricted `LocalService` account.
- A message is displayed for a paper jam, an open cover, missing paper or a missing cartridge.
- Log file: `C:\ProgramData\LBP1120\journal.txt`. It contains your printer's serial number: remove it before posting the log.

## Status

| Tested on one real printer | Not tested yet |
|---|---|
| Windows 10 and Windows 11, 64-bit | Paper jam and out-of-paper messages |
| Images, 5-page PDF | Other CAPT v1 printers |

A4 only: other sizes are scaled to fit A4. Black and white, 600 dpi, single-sided.

libcapt also targets the LBP-800, LBP-810, LBP-1210 and LBP-3200. This program deliberately refuses any printer
other than the LBP-1120, but it could be a starting point for them.

## Build

In PowerShell, on 64-bit Windows:

```powershell
git clone --recursive https://github.com/cenacrew/canon-lbp1120-windows-x64
cd canon-lbp1120-windows-x64
powershell -ExecutionPolicy Bypass -File build.ps1
```

The script downloads Zig, 7-Zip and Ghostscript, checks their SHA-256 and creates the zip in `dist`. It installs nothing.

Diagnostic commands: `lbp1120.exe etat` (status, prints nothing) and `lbp1120.exe test` (prints a test page).

## License

BSD 2-Clause, see [LICENSE](LICENSE). The release zip also contains Ghostscript (AGPL v3): see [THIRD_PARTY.md](THIRD_PARTY.md).
The hard part, the CAPT protocol, is the work of [libcapt](https://github.com/darkvision77/libcapt).

Provided as is, without warranty or support. Not affiliated with Canon.
