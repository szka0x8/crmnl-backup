# crmnl-backup

backup tool for windows. pick folders and files, it copies them into a dated folder and zips it.

- sections with include, skip and exclude rules
- waits for programs that lock files to close
- skips files in use instead of failing, lists them in the log
- zips with the tar built into windows, nothing else to install
- setup is saved in `backup.cfg` next to the exe

## use

download the exe from releases, run it, add your folders in the Sections tab, hit Start backup.
see `backup.example.cfg` for all options.
