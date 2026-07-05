# NOAT — No Admin Title

NOAT is a local, single-user tool that tries to strip the `Administrator: ` prefix from the title of an elevated `cmd.exe`, `powershell.exe`, or `pwsh.exe` session.

## What it does

When run from an elevated shell, `noat.exe` injects `noat.dll` into the shell process that launched it. The DLL uses MinHook to intercept `SetConsoleTitleW`/`SetConsoleTitleA` and removes the literal `Administrator: ` prefix before the original API is called.

## Files

- `noat.exe` — injector
- `noat.dll` — hook DLL
- `Makefile` — MSYS2 UCRT64 GCC build

## Build

Requires:

- MSYS2 with the `ucrt64` toolchain (`c:\msys64\ucrt64\bin\g++.exe`)
- MinHook cloned to `..\..\repos\minhook` relative to the project directory (e.g. `E:\repos\minhook` if the project is at `E:\projects\noat`)

Open a PowerShell prompt with the UCRT64 toolchain on `PATH` and run:

```powershell
$env:PATH = "c:\msys64\ucrt64\bin;c:\msys64\usr\bin;" + $env:PATH
c:\msys64\usr\bin\make.exe -C <noat-dir>
```

If MinHook is somewhere else, override it:

```powershell
c:\msys64\usr\bin\make.exe -C <noat-dir> MINHOOK_ROOT=<minhook-dir>
```

The Makefile compiles the MinHook sources directly into `noat.dll`.

## Usage

1. Open an elevated `cmd.exe`, `powershell.exe`, or `pwsh.exe` (or an elevated tab in Windows Terminal).
2. Run `noat.exe` from that prompt.
3. If the parent process is a supported shell and the DLL is not already loaded, you will see `noat: attached`.

Run `noat.exe -h` or `noat.exe --help` for the full options list.

### Unload

If the DLL is already loaded in the current shell, a second run prints:

```
noat: already attached; did you mean --unload / -u?
```

To remove the hook from the current shell, run:

```shell
<noat-dir>\noat.exe -u
```

### Silent mode

For auto-start scenarios, use `-s` / `--silent` to suppress all output:

```shell
<noat-dir>\noat.exe -s
```

## Optional configuration (`noat.ini`)

NOAT looks for a file named `noat.ini` next to `noat.dll` (i.e. in the same directory as `noat.exe`). If it exists, the `[replace]` section is read and applied to the console title in addition to the `Administrator: ` prefix removal.

Example `noat.ini`:

```ini
[replace]
foo=bar
LongProcessName=Short
```

With this file, a title like `Administrator: LongProcessName: Command Prompt` becomes `Short: Command Prompt`.

A sample file is provided as `noat.ini.example`. Copy or rename it to `noat.ini` and edit the entries.

## Auto-run on every `cmd.exe` (ANSICON-style)

The same mechanism ANSICON used: NOAT can register itself in `cmd.exe`'s `AutoRun` registry value. This is a per-user setting (`HKCU\Software\Microsoft\Command Processor\AutoRun`) that runs a command every time `cmd.exe` starts.

### Install

```shell
<noat-dir>\noat.exe -i
```

This writes a value like `"<noat-dir>\\noat.exe" -s` to the `AutoRun` key. If you already have an `AutoRun` command, NOAT appends itself with `&&` so the existing command is preserved.

### Uninstall

```shell
<noat-dir>\noat.exe -d
```

This removes only the NOAT entry, leaving any other `AutoRun` commands intact.

> This affects every `cmd.exe` started by the current user, including Windows Terminal tabs, standalone console windows, and `cmd.exe` invoked by other programs. It does **not** affect PowerShell (`powershell.exe` / `pwsh.exe`); for those, use the PowerShell profile method or the Windows Terminal profile method below.

## PowerShell profile auto-run

To make NOAT run automatically in every `powershell.exe` / `pwsh.exe` session, add it to your PowerShell profile.

1. Find your profile path:

```powershell
$PROFILE
```

2. Create the profile file if it does not exist:

```powershell
New-Item -ItemType File -Path $PROFILE -Force
```

3. Add this line to the profile, replacing `<noat-dir>` with the actual path:

```powershell
& "<noat-dir>\noat.exe" -s
```

4. Save and restart PowerShell.

> If the profile is not signed, you may need to set the execution policy to allow local scripts. This is a PowerShell security decision, not a NOAT requirement. Example:
>
> ```powershell
> Set-ExecutionPolicy -ExecutionPolicy RemoteSigned -Scope CurrentUser
> ```

## Windows Terminal auto-run (alternative)

If you only want the hook inside Windows Terminal, add it to a profile.

### Replace the default Command Prompt profile

In Windows Terminal settings (`Ctrl + ,`), find the default Command Prompt profile and change its `commandline` to:

```json
"commandline": "cmd.exe /k \"<noat-dir>\\noat.exe -s\""
```

### Add a separate "Admin cmd (noat)" profile

```json
{
    "name": "Admin cmd (noat)",
    "commandline": "cmd.exe /k \"<noat-dir>\\noat.exe -s\"",
    "guid": "{12345678-1234-1234-1234-123456789012}",
    "hidden": false
}
```

Generate a fresh GUID for the `guid` field.

> This only works for tabs opened through Windows Terminal. It does not change system-wide `cmd.exe` behavior.

## Current limitation

The `SetConsoleTitleW` hook is installed successfully and strips the prefix on the API call, but the prefix is re-applied by the console host (`conhost.exe` for classic console windows, or Windows Terminal for tabs). This means the visible title still shows `Administrator: ...` after running `noat.exe`.

In testing:

- In a standalone elevated `cmd.exe` window, the title remains `Administrator: ...` after `noat.exe` and after `title Foo`.
- In an elevated `cmd` tab in Windows Terminal, the tab title remains `Administrator: Command Prompt` / `Administrator:  Foo` after `noat.exe`.

Because the prefix is enforced by the host, not by the string passed to `SetConsoleTitleW`, the in-process hook approach does not fully achieve the stated goal on Windows 11 24H2.

## Alternatives that do work

- **Modify `cmd.exe.mui`**: the localized string `Administrator: %0` lives in `C:\Windows\System32\<locale>\cmd.exe.mui`. Replacing it with a single space or empty string removes the prefix system-wide. This requires taking ownership, editing the MUI, and running `mcbuilder.exe`.
- **Windows Terminal settings**: use `suppressApplicationTitle` + `tabTitle`, but this prevents the `title` command from updating the tab dynamically.

## Security notes

- This is a local, single-user tool only.
- Do not distribute the compiled binaries or injection code as a product.
- Injection/hooking is commonly flagged by antivirus and endpoint protection.
- The tool is a no-op when run unelevated.
