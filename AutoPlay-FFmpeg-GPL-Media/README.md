# AutoCard-GPL-Media

Corresponding source, patches, build scripts, and standalone optical catalog tool for the
**GPL-3.0-or-later** independent command-line tool group accompanied with AutoCard / AutoPlay:
- fmpeg-gpl.exe, fprobe-gpl.exe
- vcodec-gpl-63.dll, vdevice-gpl-63.dll, vfilter-gpl-12.dll, vformat-gpl-63.dll,
  vutil-gpl-61.dll, swresample-gpl-7.dll, swscale-gpl-10.dll
- utocard-optical-gpl.exe

## Build Reproduction (Windows x64 / MSYS2 MINGW64)
### 1. Suffixed GPL FFmpeg (fmpeg-gpl.exe / fprobe-gpl.exe / *-gpl-*.dll)
1. Extract FFmpeg 9.0.2 (SHA-256: 8C3850283EB25FA026482078A04051E0BE17347B09EF81A0849BEC15A96E002E).
2. Apply all .patch files in patches/ (25 shared + 3 GPL-only patches).
3. Run FLAVOR=gpl ./scripts/build-ffmpeg.sh (--enable-gpl --enable-version3 --enable-shared --build-suffix=-gpl --progs-suffix=-gpl).

### 2. Standalone Optical Catalog CLI (utocard-optical-gpl.exe)
Run pwsh ./autocard-optical-gpl/Build.ps1 -Configuration Release (links ONLY libdvdnav-4.dll, libdvdread-8.dll, libcdio-21.dll, libcdio_cdda-2.dll, zero FFmpeg / AutoCard / libbluray).

## GPL Upstream Dependencies
- **x264** (libx264-165.dll, GPL-2.0-or-later)
- **x265** (libx265-217.dll, GPL-2.0-or-later, 8/10/12-bit multilib)
- **davs2** (libdavs2-16.dll, GPL-2.0-or-later)
- **libdvdread** (libdvdread-8.dll, GPL-2.0-or-later)
- **libdvdnav** (libdvdnav-4.dll, GPL-2.0-or-later)
- **libcdio** (libcdio-21.dll, GPL-3.0-or-later)
- **libcdio-paranoia** (libcdio_cdda-2.dll, libcdio_paranoia-2.dll, GPL-3.0-or-later)

## User Replacement Freedom
No DRM or binary hash lock is enforced on any GPL executable. Replace directly in 	ools/
(standalone builds) or configure **Settings -> Custom GPL FFmpeg Directory** (AUTOCARD_GPL_FFMPEG_DIR)
in any edition including Microsoft Store MSIX.