# crmnl-backup

backup and restore tool for windows. back up your files and settings before a reset, restore them on the fresh install.

- documents, pictures, desktop, firefox profile and any folder you add
- windows settings: dark mode, accent color, taskbar, explorer, mouse, keyboard, wallpaper
- installed apps, reinstalled with winget on restore
- everything goes back to where it was, also under a different user name
- skips files in use instead of failing, lists them in the log
- one zip, made with the tar built into windows

## use

1. run `crmnl-backup.exe`, pick what to back up, hit Start backup
2. copy the zip somewhere safe (usb stick, cloud)
3. after the reset run it again, Restore tab, open the zip, Restore selected

setup is saved in `backup.cfg` next to the exe, see `backup.example.cfg` for all options.
