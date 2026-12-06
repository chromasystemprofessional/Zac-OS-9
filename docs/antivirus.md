# The virus check

ClamAV, turned on in the Security control panel (`shell/panels/security.cpp`,
the Virus Check group). Nothing is installed until it is
turned on.

## Parts

| Part | What it does |
|---|---|
| `system/antivirus/zacos9-av-helper` | Root, through pkexec. `enable`: installs `clamav` and `clamav-freshclam` from Debian's archive the first time (APT::Status-Fd progress on stdout), turns on `clamav-freshclam.service`, and gives `package:clamav-freshclam` an Internet rule in WhiteGate (`SetAppRule`; new systems get it from `share/whitegate/50-zacos9.json`). `disable`: turns the service off. `update`: stops the service, runs `freshclam --stdout`, starts it again. Nothing else is accepted. |
| `50-zacos9-antivirus.rules` | Administrators at the computer (local, active, `sudo` group) need no password, as for Debian's archive in Software. |
| `shell/antivirus/zacos9-antivirus --watch` | Login item (`/etc/xdg/autostart/zacos9-antivirus-watch.desktop`). Exits unless `av-download-scan=on` in desktop.conf and `clamscan` is installed. Watches the Downloads folder (`QStandardPaths::DownloadLocation`); a file is scanned once it has kept its size and time for a 2-second tick and has its real name (not `.part`, `.crdownload`…). One `nice clamscan` at a time; nothing is scanned until the first definitions exist. Quits within 2 s of the panel turning the check off. One per user (a local socket). |
| `zacos9-antivirus --scan [FOLDER]` | The Scan window: `find` counts the files, `clamscan --recursive` scans them, the quarantine excluded. |
| `zacos9-antivirus --quarantine` | The Quarantine window: Put Back (under a free name if the old one is taken), Delete. |
| `shell/antivirus/avcore.cpp` | What has no window: reading `clamscan --stdout --no-summary`, the definitions' state (`/var/lib/clamav`, `ZACOS9_CLAMAV_DB` in tests), the quarantine (`~/.local/share/zacos9/Quarantine`, `ZACOS9_QUARANTINE` in tests): `ID.data` with no permissions beside `ID.json` (original path, virus, time, size). |

What is found is moved to the quarantine and reported with an alert; every
background result is appended to `~/.local/state/zacos9/antivirus.log`.

`clamd` is not used: it would keep the definitions in memory (about 1 GB)
all the time. Each scan loads them instead, which takes some seconds.

## Tests

`antivirus-core` (avcore: the report, partial downloads, definitions, the
quarantine), `antivirus-authorization` (the polkit rule), `antivirus-helper`
(the helper refuses anything but its verbs, and runs only as root). The rest
was checked by hand on Debian 13: installing from the panel, the EICAR test
file in Downloads, a folder scan, Update Now, turning it off.
