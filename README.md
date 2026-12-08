<p align="center">
  <img src="images/crmnl-banner.png" alt="crmnl" width="420" />
</p>

<h1 align="center">crmnl-backup</h1>

<p align="center">back up your pc before a windows reset, put everything back after.</p>

<p align="center">
  <a href="https://github.com/szka0x8/crmnl-backup/releases/latest"><img src="https://img.shields.io/github/v/release/szka0x8/crmnl-backup?style=for-the-badge&color=181818&label=download" alt="Download" /></a>
</p>

## why

every windows reset was the same: hunting down where each app keeps its configs, copying folders by hand, then spending hours setting dark mode, the taskbar, mouse settings and reinstalling every program. most people don't even know where their stuff lives. i wanted one small tool that knows it for me, so a reset takes minutes instead of an evening.

## what it does

- finds your files, browsers and app configs by itself, you just pick
- saves your windows config: dark mode, colors, taskbar, wallpaper, mouse, keyboard
- reinstalls your apps with winget on restore
- add any folder or file, leave out what you don't need
- one zip with the tool inside

## use

1. run `crmnl-backup.exe`, pick what you want, **Back up now**
2. copy the zip to a usb stick or the cloud
3. on the new windows: extract the zip, run `crmnl-backup.exe` from it, **Restore now**, restart

needs admin. windows may show a smartscreen warning because the exe isn't signed: more info, run anyway.
