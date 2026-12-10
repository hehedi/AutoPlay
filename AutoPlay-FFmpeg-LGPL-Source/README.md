# AutoCard-LGPL-Source

Corresponding source, patches, build scripts, and dependency manifests for the
**LGPL-3.0-or-later** shared FFmpeg 9.0.2 core bundled with AutoCard / AutoPlay / AutoLibrary.

## Upstream FFmpeg Source
- Version: 9.0.2
- URL: https://ffmpeg.org/releases/ffmpeg-9.0.2.tar.xz
- SHA-256: 8C3850283EB25FA026482078A04051E0BE17347B09EF81A0849BEC15A96E002E
- GPG Fingerprint: FCF986EA15E6E293A5644F10B4322F04D67658D8

## Build Reproduction (Windows x64 / MSYS2 MINGW64)
1. Extract fmpeg-9.0.2.tar.xz and apply every .patch in patches/ (25 shared patches; zero GPL patches).
2. Run FLAVOR=lgpl ./scripts/build-ffmpeg.sh (configures --enable-version3 --enable-shared, NO --enable-gpl and NO --enable-nonfree).
3. Stage companion LGPL/permissive DLLs with ./scripts/stage-dlls.sh.
4. Verify LGPL compliance and zero GPL imports via Assert-FfmpegGplGate.ps1.

## LGPL & Open-Source Companion Dependencies
- **libplacebo 7.377.0** (LGPL-2.1-or-later, commit 285d1cc8af2ab79b72ac662eb09736de8c12392b)
- **libbluray 1.5.0** + libbluray-j2se-1.5.0.jar + libbluray-awt-j2se-1.5.0.jar (LGPL-2.1-or-later)
- **Eclipse Temurin OpenJDK JRE** (GPL-2.0 with Classpath Exception, bundled under modules/optical/jre/ for BD-J menus): upstream source available at https://github.com/adoptium/temurin-build and https://github.com/openjdk/jdk
- **LibRaw** (LGPL-2.1 / CDDL-1.0)
- **lame, zvbi, glib2, fribidi, libiconv, gettext, graphite2** (LGPL / MSYS2 MINGW64 packages; see BUILD-NOTICE.txt)
- **FreeType** (FTL — *Portions of this software are copyright © 2026 The FreeType Project (www.freetype.org). All rights reserved.*)

## Replacing Shared LGPL Libraries (Standalone Editions)
Users may rebuild and replace vutil-61.dll, vcodec-63.dll, vformat-63.dll,
vfilter-12.dll, vdevice-63.dll, swresample-7.dll, and swscale-10.dll in 	ools/.
Set AUTOCARD_ALLOW_CUSTOM_LGPL=1 when manifest verification is enabled.