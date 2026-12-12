# WinRecycleCleaner

A C++17 command-line utility for permanently removing Windows Recycle Bin entries older than a configurable retention period. It scans local fixed and removable volumes, including volumes without drive letters, and all valid user SID directories.

## Usage

Run from an elevated administrator console.

```powershell
.\recycle_cleaner.exe 60 --dry-run
.\recycle_cleaner.exe
.\recycle_cleaner.exe 90
.\recycle_cleaner.exe 60 --apply
.\recycle_cleaner.exe --help
```

The default retention period is 60 days. Accepted values are 1–36500 days. Running without arguments permanently deletes expired entries. Use `--dry-run` to preview candidates without modifying the filesystem. The optional `--apply` flag explicitly selects permanent deletion.

The cleaner uses the original deletion timestamp in the paired `$I` metadata, not the modification time. It processes `$R` payloads before removing their metadata, deletes symbolic links and directory junctions without following their targets, and retains invalid or unpaired entries. It opens descendants relative to validated directory handles. Deletion is irreversible and directory deletion is not transactional.

## Build and test

Install Visual Studio with the C++ desktop workload, CMake and PowerShell 7.

```powershell
cmake -S . -B build -A x64 -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Run native integration tests from an elevated console. The integration harness is built separately from the production executable and uses temporary test directories. GitHub Actions runs portable parser tests with sanitizers and native filesystem tests on Windows before packaging the executable and publishing a release.

Exit codes: 0 = completed without reported errors or skipped entries; 1 = one or more errors or skipped entries; 2 = invalid arguments or fatal error.
