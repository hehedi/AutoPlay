// autocard-optical-gpl — Independent DVD-Video and Audio CD catalog CLI
// Copyright (C) 2026 AutoCard Contributors
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dvdnav/dvdnav.h>
#include <dvdread/dvd_reader.h>
#include <dvdread/ifo_read.h>
#include <cdio/cdio.h>
#include <cdio/paranoia/cdda.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr const char* kProgramName = "autocard-optical-gpl";
constexpr const char* kProgramVersion = "1.0.0";

std::string WideToUtf8(const wchar_t* wide) {
    if (!wide || !*wide) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        throw std::runtime_error("Command-line path is not valid UTF-16");
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, out.data(), needed, nullptr, nullptr) <= 0) {
        throw std::runtime_error("Failed to convert UTF-16 path to UTF-8");
    }
    return out;
}

void DvdCatalogLog(void*, dvdnav_logger_level_t, const char* format, va_list arguments) {
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
}

// 仅读取 DVD 导航 IFO 元数据，不启动音视频解码器。
int ReadDvdCatalog(const std::string& root) {
    dvdnav_t* raw = nullptr;
    const dvdnav_logger_cb logger{DvdCatalogLog};
    if (dvdnav_open2(&raw, nullptr, &logger, root.c_str()) != DVDNAV_STATUS_OK) {
        throw std::runtime_error("DVD navigation information could not be opened");
    }
    const auto closeNav = [](dvdnav_t* value) { dvdnav_close(value); };
    std::unique_ptr<dvdnav_t, decltype(closeNav)> navigation(raw, closeNav);

    int32_t count = 0;
    if (dvdnav_get_number_of_titles(raw, &count) != DVDNAV_STATUS_OK || count < 1 || count > 99) {
        throw std::runtime_error("DVD title count is outside the supported range");
    }

    std::unique_ptr<dvd_reader_t, decltype(&DVDClose)> reader(DVDOpen(root.c_str()), DVDClose);
    if (!reader) {
        throw std::runtime_error("DVD navigation files cannot be opened");
    }
    std::unique_ptr<ifo_handle_t, decltype(&ifoClose)> vmg(ifoOpen(reader.get(), 0), ifoClose);
    if (!vmg || !vmg->tt_srpt || vmg->tt_srpt->nr_of_srpts != count) {
        throw std::runtime_error("DVD title tables disagree");
    }

    struct Title {
        int number;
        int chapters;
        int angles;
        int vts;
        uint64_t duration;
    };
    std::vector<Title> titles;
    titles.reserve(static_cast<size_t>(count));

    for (int title = 1; title <= count; title++) {
        int32_t parts = 0;
        int32_t angles = 1;
        if (dvdnav_get_number_of_parts(raw, title, &parts) != DVDNAV_STATUS_OK || parts < 1 || parts > 999) {
            throw std::runtime_error("DVD chapter count is invalid");
        }
        if (dvdnav_get_number_of_angles(raw, title, &angles) != DVDNAV_STATUS_OK || angles < 1 || angles > 9) {
            throw std::runtime_error("DVD angle count is invalid");
        }
        uint64_t* times = nullptr;
        uint64_t duration = 0;
        const auto actual = dvdnav_describe_title_chapters(raw, title, &times, &duration);
        free(times);
        if (!actual || actual > 999 || !duration || duration > 100ULL * 3600 * 90000) {
            throw std::runtime_error("DVD title duration or chapter index is invalid");
        }
        const int vts = vmg->tt_srpt->title[title - 1].title_set_nr;
        if (vts < 1 || vts > 99) {
            throw std::runtime_error("DVD title set is invalid");
        }
        titles.push_back({title, static_cast<int>(actual), angles, vts, duration});
    }

    // 全部标题校验通过后再输出完整 JSON，防止中途失败产生半截结果。
    printf("{\"version\":1,\"titles\":[");
    for (size_t index = 0; index < titles.size(); index++) {
        const auto& title = titles[index];
        printf("%s{\"number\":%d,\"chapters\":%d,\"angles\":%d,\"vts\":%d,\"duration90k\":%llu}",
               index ? "," : "", title.number, title.chapters, title.angles, title.vts,
               static_cast<unsigned long long>(title.duration));
    }
    printf("]}\n");
    return 0;
}

// FNV-1a 64-bit 目录指纹，仅用于检测换盘，不作为音频内容校验。
uint64_t CdTocFingerprint(const cdrom_drive_t* drive) {
    uint64_t hash = 14695981039346656037ULL;
    const auto mix = [&hash](uint8_t value) {
        hash = (hash ^ static_cast<uint64_t>(value)) * 1099511628211ULL;
    };
    const uint8_t trackCount = static_cast<uint8_t>(drive->tracks);
    const size_t entries = static_cast<size_t>(trackCount) + 1;
    mix(trackCount);
    for (size_t i = 0; i < entries; i++) {
        mix(static_cast<uint8_t>(drive->disc_toc[i].bTrack));
        const uint32_t sector = static_cast<uint32_t>(static_cast<int32_t>(drive->disc_toc[i].dwStartSector));
        mix(static_cast<uint8_t>(sector & 0xFFu));
        mix(static_cast<uint8_t>((sector >> 8) & 0xFFu));
        mix(static_cast<uint8_t>((sector >> 16) & 0xFFu));
        mix(static_cast<uint8_t>((sector >> 24) & 0xFFu));
    }
    return hash;
}

int ReadCdCatalog(const std::string& source) {
    char* diagnostic = nullptr;
    // libcdio 镜像驱动按正斜杠解析 CUE 旁的 BIN 相对路径；保持设备名不变。
    std::string location = source;
    std::replace(location.begin(), location.end(), '\\', '/');
    auto* raw = cdio_cddap_identify(location.c_str(), CDDA_MESSAGE_LOGIT, &diagnostic);
    if (diagnostic) {
        fputs(diagnostic, stderr);
        free(diagnostic);
    }
    const auto closeDrive = [](cdrom_drive_t* drive) {
        if (drive) cdio_cddap_close(drive);
    };
    std::unique_ptr<cdrom_drive_t, decltype(closeDrive)> drive(raw, closeDrive);
    if (!drive || cdio_cddap_open(drive.get()) < 0 || !drive->opened) {
        throw std::runtime_error("Audio CD could not be opened");
    }
    if (drive->tracks < 1 || drive->tracks > 99) {
        throw std::runtime_error("CD track count is invalid");
    }

    const bool physical = cdio_get_driver_id(drive->p_cdio) == DRIVER_WIN32;
    const uint64_t fingerprint = CdTocFingerprint(drive.get());
    struct Track {
        unsigned number;
        int first;
        int last;
        bool preEmphasis;
    };
    std::vector<Track> tracks;
    tracks.reserve(static_cast<size_t>(drive->tracks));

    for (int index = 0; index < drive->tracks; index++) {
        const auto number = drive->disc_toc[index].bTrack;
        if (!cdio_cddap_track_audiop(drive.get(), number)) continue;
        const auto begin = cdio_cddap_track_firstsector(drive.get(), number);
        const auto end = cdio_cddap_track_lastsector(drive.get(), number);
        if (begin < 0 || end < begin) {
            throw std::runtime_error("CD audio track range is invalid");
        }
        const bool emphasis = cdio_get_track_preemphasis(drive->p_cdio, number) == CDIO_TRACK_FLAG_TRUE;
        tracks.push_back({static_cast<unsigned>(number), static_cast<int>(begin), static_cast<int>(end), emphasis});
    }

    printf("{\"version\":1,\"toc\":\"%016llX\",\"physical\":%s,\"tracks\":[",
           static_cast<unsigned long long>(fingerprint), physical ? "true" : "false");
    for (size_t i = 0; i < tracks.size(); i++) {
        printf("%s{\"number\":%u,\"first\":%d,\"last\":%d,\"preEmphasis\":%s}",
               i ? "," : "", tracks[i].number, tracks[i].first, tracks[i].last,
               tracks[i].preEmphasis ? "true" : "false");
    }
    printf("]}\n");
    return 0;
}

void PrintVersion() {
    printf("%s %s\nLicense: GPL-3.0-or-later\n", kProgramName, kProgramVersion);
}

void PrintLicense() {
    printf(
        "%s %s - Independent DVD-Video and Audio CD catalog utility\n"
        "This program is free software; you can redistribute it and/or modify\n"
        "it under the terms of the GNU General Public License as published by\n"
        "the Free Software Foundation, either version 3 of the License, or\n"
        "(at your option) any later version.\n",
        kProgramName, kProgramVersion);
}

void PrintUsage() {
    fprintf(stderr,
            "Usage:\n"
            "  %s dvd-catalog <dvd-root>\n"
            "  %s cd-catalog <cd-drive-or-cue>\n"
            "  %s --version | --license\n",
            kProgramName, kProgramName, kProgramName);
}

}  // namespace

int wmain(int argc, wchar_t* argv[]) {
    try {
        if (argc < 2) {
            PrintUsage();
            return 2;
        }
        const std::string command = WideToUtf8(argv[1]);
        if (command == "--version" || command == "-V") {
            PrintVersion();
            return 0;
        }
        if (command == "--license" || command == "-L") {
            PrintLicense();
            return 0;
        }
        if ((command == "dvd-catalog" || command == "--catalog-dvd") && argc == 3) {
            return ReadDvdCatalog(WideToUtf8(argv[2]));
        }
        if ((command == "cd-catalog" || command == "--catalog-cd") && argc == 3) {
            return ReadCdCatalog(WideToUtf8(argv[2]));
        }
        PrintUsage();
        return 2;
    } catch (const std::exception& error) {
        fprintf(stderr, "%s: %s\n", kProgramName, error.what());
        return 1;
    }
}
