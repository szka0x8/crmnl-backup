# crmnl-backup

small backup and restore tool for windows. back up your stuff before a reset, put it all back on the fresh install.

- finds your files, browsers, game saves and app settings by itself
- saves your windows look: dark mode, colors, taskbar, wallpaper, mouse, keyboard
- reinstalls your apps on restore (winget)
- add any other folder or file yourself
- everything goes back where it was, even under a different user name
- one zip, works with any file names and backups over 4 GB

## use

**backup:** pick what you want in the dropdowns, hit Back up now, copy the zip to a usb stick or the cloud. the tool itself is inside the zip.

**restore:** on the fresh install extract the zip, run `crmnl-backup.exe` from it, hit Restore now, then restart.
