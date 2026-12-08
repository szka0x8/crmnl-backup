# crmnl-backup

backup tool for windows with a gui. pick folders and files, it copies them into a dated folder and zips it.

## features

- sections: each one is a folder or file to back up and becomes a folder in the backup
- per section: only certain entries, skip paths, exclude names like `node_modules`, required files, commands after copying
- waits for programs that lock files (like a browser) to close before starting
- progress, cancel, log with every warning and failed file
- files in use are skipped and listed instead of stopping the backup
- junctions and symlinks are never followed
- zips with the `tar` that ships with windows 10/11, no extra tools needed
- everything is stored in `backup.cfg` next to the exe, plain text, editable by hand

## build

needs the [crmnl](https://github.com/szka0x8/crmnl) ui library, expected next to this folder (`../crmnl`). set `CRMNL_DIR` in the cmake cache if it's somewhere else.

open the folder in visual studio 2022 or newer, pick `x64 Release`, build `crmnl-backup`. the exe is built with the static runtime so it runs on a fresh windows install.

on the first build `backup.example.cfg` is copied next to the exe as `backup.cfg`. a `local/` folder in the repo (gitignored) can hold a personal `backup.cfg` and any files it points to, those get copied next to the exe instead.

## config

```
out = %USERPROFILE%\Desktop
name = backup
zip = yes
close = firefox.exe
exclude = node_modules, .vs

[documents]
src = %USERPROFILE%\Documents
only = work, notes.txt

[code]
src = C:\Code
skip = old\project
exclude = build, out
require = keys\signing.pem

[theme]
run = reg export "HKCU\Software\Microsoft\Windows\DWM" "{dir}\dwm.reg" /y
```

see `backup.example.cfg` for every option. the app can edit all of it, the file is just there to share or version a setup.

a different config can be passed as the first argument: `crmnl-backup.exe D:\other.cfg`
