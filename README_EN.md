[简体中文](README.md) | [English](README_EN.md)

# AutoPlay

**Watch videos, listen to music, and view images — simple for daily use, ready for professional work.**

> **Release Schedule: Expected on December 24**

[Releases & Downloads](../../releases) · [AutoCard](https://github.com/hehedi/AutoCard) · [AutoLibrary](https://github.com/hehedi/AutoLibrary) · [Related Apps](#related-apps) · [Visual Overview](https://www.bilibili.com/opus/1261109162464509972) · [License](LICENSE)

Free · Windows / Linux / macOS / [Mobile](https://github.com/hehedi/AutoPlay-Mobile) · Multilingual

AutoPlay is a cross-platform media player with a unified feature set across supported systems. Alongside everyday audio, video, and image formats, it directly opens cinema camera originals, image sequences, camera RAW photos, Live Photos, and PSD files — bringing HDR tone mapping, LUT preview, frame-accurate stepping, A/B comparison, and video/audio scopes into a single player.

An open API is available for developing custom plugins, with built-in plugins included for reference: [Plugin API Documentation](https://github.com/hehedi/AutoPlay/tree/main/extensions)

AutoPlay runs standalone, or works alongside AutoCard for media offload and AutoLibrary for asset management.

AutoCard, AutoPlay, and AutoLibrary do not collect your personal data. All processing runs locally, and the core applications do not connect to the internet.

![AutoPlay Main Interface](docs/autoplay-main.png)

## Please Note

- The optional **Plugin Library** includes an **Online Metadata** plugin that connects to target platforms to fetch media information (see the plugin's About page for details). If you do not want this behavior, you can skip installing the Plugin Library, or remove the plugin later under *Settings > Plugins*.
- **Diagnostic Logs** record basic device information when troubleshooting (see *Settings > Diagnostic Logs* for details). This option is turned off by default.

## Key Features

| Feature | Description |
| --- | --- |
| **Cinema & Pro Footage** | Native playback for MXF, ProRes, BRAW, R3D, ProRes RAW, ARRIRAW / ARRICORE, and image sequences. |
| **Images, RAW & Layers** | Opens common image formats, HEIF, JPEG XL, Live Photos, camera RAW, and alpha-channel media; view individual layers in PSD files and image sequences directly inside the player. |
| **HDR, Passthrough & LUTs** | Supports HDR10, HDR10+, HLG, and Dolby Vision (MEL / FEL) with adjustable SDR tone mapping or native exclusive display passthrough; load custom external LUTs. |
| **Music & Audio Chain** | Audio engine with I/O isolation, WASAPI Exclusive, ASIO, and DSD output, plus full signal-path readout; built-in local lyrics enhancement. |
| **Frame-Accurate Review** | Frame-by-frame stepping, SMPTE timecode, and A-B loop; switch between full and reduced playback resolution, with frame-drop indicators for read, decode, and render stages. |
| **A/B Comparison** | Side-by-side, split-wipe, and difference views; load a reference image or comparison video and adjust timeline offsets independently for synced playback or frame-by-frame checks. |
| **Video & Audio Scopes** | Luma waveform, RGB histogram, white-balance assist, and per-channel audio waveform and spectrum displays. |
| **Capture, Recording & Markup** | Save lossless still frames, comparison views, waveform snapshots, or video clips with in/out points; add text, arrows, boxes, and mosaic blur directly onto frames. |
| **Devices, Casting & Shell** | Reads optical drives (including disc menus), capture cards, and webcams; supports NDI, DLNA, and browser-accessible LAN casting, plus file explorer thumbnails. |

**For more detailed walkthroughs, please check the Microsoft Store or Steam page (coming soon).**

<a id="related-apps"></a>

## Working with AutoCard & AutoLibrary

| Application | What It Does |
| --- | --- |
| **AutoPlay** | Everyday media playback, image/layer viewing, and professional footage review. Runs standalone. |
| **[AutoCard](https://github.com/hehedi/AutoCard)** | DIT offload tool for production teams. Auto-detects camera models, archives footage by project, date, camera, and reel, and copies to multiple drives simultaneously with checksum verification and offload reports. Shares AutoPlay's review engine (hold Space for quick preview) and supports batch proxy transcoding before editing. |
| **[AutoLibrary](https://github.com/hehedi/AutoLibrary)** | Local media asset library managing videos, photos, and music in one place, with category search, photo wall, album/artist linking, and a TV big-screen mode. Its lightweight server supports Docker deployment and multi-client access, streaming raw media for lossless local hardware decoding on the playback device, plus authorized cross-client remote control. |

Both companion tools are also free. The AutoLibrary client requires AutoPlay for playback, while AutoLibrary handles indexing, organization, and metadata management. Installing AutoPlay does not require AutoCard.

## Download & Installation

1. Download the build for your platform from [Releases](../../releases) and check the release notes for supported features and compatibility.
2. On Windows, `Setup.exe` and `Setup-1.bin` must come from the same release batch and be placed in the same folder before running the installer.
3. All components are selected by default during setup, or you can choose only the pro codecs, audio modules, thumbnails, casting, and extensions you need.
4. Once installed, open media files directly. Audio output devices, default file associations, and preferences can be configured in Settings.

**The software and all functional components are free.** Optional components you don't use can be unchecked during installation, or deleted later from the in-app "About" page to save disk space and reinstalled whenever needed.

**Additional Notes**

HDR display, exclusive passthrough, WASAPI / ASIO, and File Explorer thumbnails on Windows depend on OS support and corresponding system components. For other platforms, please refer to the respective release notes.

Playback performance for high-resolution, high-frame-rate, and RAW footage depends on CPU, GPU, drivers, storage speed, and active scope processing. Full- and reduced-resolution modes offer different playback trade-offs; full-frame-rate playback is not promised on every device.

Scopes, difference views, and display adjustments are intended to assist review and do not by themselves verify physical hardware calibration. Available processing features vary depending on the format and active playback path.

## Origin

AutoPlay originally started as a quick-preview window inside AutoCard's media browser, and later grew into a standalone player driven by both on-set work and everyday media needs. The idea has stayed simple: make the review tools used during shoots just as convenient for watching movies, listening to music, and viewing photos.

[Early development notes & visual showcase (Chinese) →](https://www.bilibili.com/opus/1261109162464509972)

## Language & License

Multiple languages are built in. You can also place additional translation files into the `language` folder inside the application directory to add other languages.

This software is **free to use under a proprietary license; source code is not publicly available**. Please refer to [`LICENSE`](LICENSE) for usage and redistribution restrictions. Third-party component notices can be found on the in-app "About" page and in the accompanying license files.

Copyright © 2026 **hehedi**. All Rights Reserved.
