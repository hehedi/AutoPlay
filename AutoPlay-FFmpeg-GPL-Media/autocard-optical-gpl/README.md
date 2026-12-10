# autocard-optical-gpl

Independent DVD-Video and Audio CD catalog CLI licensed under **GNU General Public License v3.0 or later (GPL-3.0-or-later)**.

- **Zero dependency** on any closed-source AutoCard headers, libraries, FFmpeg, or `libbluray`.
- Dynamically links only `libdvdnav-4.dll`, `libdvdread-8.dll`, `libcdio_cdda-2.dll`, `libcdio-21.dll`, MinGW runtime DLLs, and Windows system DLLs.
- Build on Windows (MSYS2 MinGW64):
  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File Windows/src/gpl/autocard-optical-gpl/Build.ps1 -Configuration Release
  ```
- CLI interface:
  - `autocard-optical-gpl.exe dvd-catalog <dvd-root>`
  - `autocard-optical-gpl.exe cd-catalog <cd-drive-or-cue>`
  - `autocard-optical-gpl.exe --version` | `--license`
