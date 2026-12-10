#ifndef AUTOPLAY_HEVC_H
#define AUTOPLAY_HEVC_H

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C" {
#endif

#define AP_HEVC_API __attribute__((visibility("default")))

typedef struct ApHevcDecoder ApHevcDecoder;

enum ApHevcStatus {
    AP_HEVC_OK = 0,
    AP_HEVC_AGAIN = 1,
    AP_HEVC_EOS = 2,
    AP_HEVC_INVALID = -1,
    AP_HEVC_MEMORY = -2,
    AP_HEVC_CODEC = -3,
    AP_HEVC_FORMAT = -4,
    AP_HEVC_SURFACE = -5,
    AP_HEVC_BOUNDS = -6,
};

typedef struct ApHevcFrame {
    int32_t width;
    int32_t height;
    int64_t pts_us;
    int32_t source_bit_depth;
    int32_t color_matrix;
    int32_t color_range;
    int32_t reserved;
} ApHevcFrame;

/* 同一实例由调用方串行使用。CSD 与单个 access unit 均使用 Annex-B，输入在调用内复制。 */
AP_HEVC_API int32_t ap_hevc_open(const uint8_t *csd, int32_t bytes, ApHevcDecoder **output);
/* 通用软件视频解码器入口：支持 hevc/h264/vp9/vp8/mpeg4/mpeg2video/prores/dnxhd/mjpeg/vc1，允许空 CSD 或长度前缀。 */
AP_HEVC_API int32_t ap_video_open(const char *codec_name, const uint8_t *csd, int32_t bytes, ApHevcDecoder **output);
AP_HEVC_API int32_t ap_hevc_send(ApHevcDecoder *decoder, const uint8_t *data, int32_t bytes,
                                int64_t pts_us, int32_t key);
/* 通用送包接口：不做 Annex-B 前缀限制，支持任意 FFmpeg 视频解码器访问单元。 */
AP_HEVC_API int32_t ap_video_send(ApHevcDecoder *decoder, const uint8_t *data, int32_t bytes,
                                 int64_t pts_us, int32_t key);
/* 成功时持有一帧，下一次 receive、flush 或 close 会释放。空地址/零长度 send 请求 drain。 */
AP_HEVC_API int32_t ap_hevc_receive(ApHevcDecoder *decoder, ApHevcFrame *output);
/* env 为调用线程的 JNIEnv*。surface 是 Java android.view.Surface，null 时显式解绑。 */
AP_HEVC_API int32_t ap_hevc_set_surface(ApHevcDecoder *decoder, void *env, void *surface);
/* 设置期望的最大呈现尺寸（保持宽高比且对齐偶数；传 0 表示原画尺寸），用于移动端回放分辨率档位。 */
AP_HEVC_API int32_t ap_hevc_set_output_size(ApHevcDecoder *decoder, int32_t max_width, int32_t max_height);
/* 将当前帧以 RGBA8888 SDR 写入并提交到已设置的 Surface。 */
AP_HEVC_API int32_t ap_hevc_present(ApHevcDecoder *decoder);
/* 验收可将当前帧拷贝到调用方缓冲区。stride 和 capacity 均为字节。 */
AP_HEVC_API int32_t ap_hevc_copy_rgba(ApHevcDecoder *decoder, uint8_t *rgba,
                                     int32_t stride, size_t capacity);
AP_HEVC_API void ap_hevc_flush(ApHevcDecoder *decoder);
AP_HEVC_API void ap_hevc_close(ApHevcDecoder *decoder);
AP_HEVC_API const char *ap_hevc_last_error(const ApHevcDecoder *decoder);
AP_HEVC_API const char *ap_hevc_version(void);
AP_HEVC_API const char *ap_hevc_decoder_name(const ApHevcDecoder *decoder);

typedef struct ApDvdSource ApDvdSource;
typedef int (*ApDvdRead)(void *opaque, uint8_t *buffer, int length);
typedef int64_t (*ApDvdSeek)(void *opaque, int64_t offset, int whence);
/* PCM 数据只在回调期间有效。PTS 使用与视频帧相同的标题零点。 */
typedef void (*ApDvdAudio)(void *opaque, const int16_t *samples, int32_t frames, int32_t rate,
                           int32_t channels, int64_t pts_us);
typedef struct ApDvdAudioTrack {
    int32_t stream_id, sample_rate, channels;
} ApDvdAudioTrack;
typedef struct ApDvdSubtitle {
    int64_t start_us, end_us;
    int32_t canvas_width, canvas_height, x, y, width, height;
} ApDvdSubtitle;
/* BGRA 数据只在回调期间有效，使用同一 DVD 正文时间轴。 */
typedef void (*ApDvdSubtitleSink)(void *opaque, const ApDvdSubtitle *cue, const uint8_t *bgra);

/* DVD 使用调用方已授权的可定位节目流。保留源 PTS，相对标题首个可呈现时间归零。 */
AP_HEVC_API int32_t ap_dvd_open(ApDvdRead read, ApDvdSeek seek, void *opaque, ApDvdSource **output);
AP_HEVC_API int32_t ap_dvd_next(ApDvdSource *source, ApHevcFrame *frame);
/* 有界视频帧队列使交错的音频包可提前解复用。调用方按队首送显或丢弃。 */
AP_HEVC_API int32_t ap_dvd_queue_next(ApDvdSource *source, ApHevcFrame *frame);
AP_HEVC_API int32_t ap_dvd_queue_pop(ApDvdSource *source, int32_t present);
AP_HEVC_API int32_t ap_dvd_seek(ApDvdSource *source, int64_t target_us);
AP_HEVC_API int32_t ap_dvd_set_surface(ApDvdSource *source, void *env, void *surface);
AP_HEVC_API int32_t ap_dvd_present(ApDvdSource *source);
AP_HEVC_API int32_t ap_dvd_has_audio(ApDvdSource *source);
/* 枚举实际探测到的 DVD AC-3 私有子流。返回 1 表示成功，0 表示无此项。 */
AP_HEVC_API int32_t ap_dvd_read_audio_track(ApDvdSource *source, int32_t ordinal, ApDvdAudioTrack *track);
AP_HEVC_API int32_t ap_dvd_selected_audio(ApDvdSource *source);
/* 选择子流并替换音频解码器。调用方随后从同一标题时钟重新定位。 */
AP_HEVC_API int32_t ap_dvd_select_audio(ApDvdSource *source, int32_t stream_id);
AP_HEVC_API int32_t ap_dvd_bind_audio(ApDvdSource *source, ApDvdAudio sink, void *opaque);
/* palette 为已核对的 PGC 16 色 Y/Cr/Cb 数组。sink 为空时关闭该路。 */
AP_HEVC_API int32_t ap_dvd_bind_subtitle(ApDvdSource *source, int32_t stream_id, const uint32_t *palette,
                                       ApDvdSubtitleSink sink, void *opaque);
/* 每个起点对应 16 个 Y/Cr/Cb 色值。起点是拼接标题的字节偏移，首项为零并严格递增。 */
AP_HEVC_API int32_t ap_dvd_bind_subtitle_ranges(ApDvdSource *source, int32_t stream_id, const int64_t *starts,
    const uint32_t *palettes, int32_t count, ApDvdSubtitleSink sink, void *opaque);
AP_HEVC_API const char *ap_dvd_last_error(const ApDvdSource *source);
AP_HEVC_API void ap_dvd_close(ApDvdSource *source);

/* 通用容器软件播放源（支持 MXF/MOV/MP4/MKV/TS/AVI/FLV 与多单声道相机 PCM 混音）。 */
typedef struct ApMediaSource ApMediaSource;
typedef struct ApMediaInfo {
    int32_t width;
    int32_t height;
    int32_t rotation_degrees;
    int32_t has_audio;
    int32_t audio_sample_rate;
    int32_t audio_channels;
    int64_t duration_us;
    char video_codec[32];
    char audio_codec[32];
} ApMediaInfo;

typedef struct ApMediaAudioTrack {
    int32_t stream_index;
    int32_t sample_rate;
    int32_t channels;
    int32_t is_default;
    char codec_name[32];
    char language[32];
    char title[128];
} ApMediaAudioTrack;

AP_HEVC_API int32_t ap_media_open(ApDvdRead read, ApDvdSeek seek, void *opaque, int32_t video_only,
                                 ApMediaSource **output);
AP_HEVC_API int32_t ap_media_get_info(const ApMediaSource *source, ApMediaInfo *info);
AP_HEVC_API int32_t ap_media_get_audio_track_count(const ApMediaSource *source);
AP_HEVC_API int32_t ap_media_get_audio_track(const ApMediaSource *source, int32_t ordinal, ApMediaAudioTrack *track);
AP_HEVC_API int32_t ap_media_select_audio(ApMediaSource *source, int32_t stream_index);
AP_HEVC_API int32_t ap_media_set_output_size(ApMediaSource *source, int32_t max_width, int32_t max_height);
AP_HEVC_API int32_t ap_media_bind_audio(ApMediaSource *source, ApDvdAudio sink, void *opaque);
AP_HEVC_API int32_t ap_media_set_surface(ApMediaSource *source, void *env, void *surface);
AP_HEVC_API int32_t ap_media_queue_next(ApMediaSource *source, ApHevcFrame *frame);
AP_HEVC_API int32_t ap_media_queue_pop(ApMediaSource *source, int32_t present);
AP_HEVC_API int32_t ap_media_copy_rgba(ApMediaSource *source, uint8_t *rgba, int32_t stride, size_t capacity);
AP_HEVC_API int32_t ap_media_seek(ApMediaSource *source, int64_t target_us);
AP_HEVC_API const char *ap_media_last_error(const ApMediaSource *source);
AP_HEVC_API void ap_media_close(ApMediaSource *source);

/* 原生内嵌字幕探测、文本/ASS 抽取（含 MKV 字体附件）与 PGS/VobSub/DVB 位图流解码。 */
typedef struct ApSubTrackInfo {
    int32_t stream_index;
    int32_t is_bitmap;
    int32_t is_default;
    int32_t is_forced;
    char codec_name[32];
    char language[32];
    char title[128];
} ApSubTrackInfo;

typedef void (*ApSubTrackCallback)(void *opaque, const ApSubTrackInfo *track,
                                   const uint8_t *extradata, int32_t extradata_size);
typedef void (*ApSubFontCallback)(void *opaque, const char *name, const uint8_t *data, int32_t size);
typedef void (*ApSubTextCallback)(void *opaque, int64_t start_us, int64_t end_us,
                                  const uint8_t *utf8, int32_t bytes);

AP_HEVC_API int32_t ap_sub_probe(ApDvdRead read, ApDvdSeek seek, void *opaque,
                                ApSubTrackCallback on_track, ApSubFontCallback on_font, void *cb_opaque);
AP_HEVC_API int32_t ap_sub_extract_text(ApDvdRead read, ApDvdSeek seek, void *opaque,
                                       int32_t stream_index, ApSubTextCallback on_header,
                                       ApSubTextCallback on_event, void *cb_opaque);

typedef struct ApSubBitmapSource ApSubBitmapSource;
AP_HEVC_API int32_t ap_sub_bitmap_open(ApDvdRead read, ApDvdSeek seek, void *opaque,
                                      int32_t stream_index, ApSubBitmapSource **output);
AP_HEVC_API int32_t ap_sub_bitmap_seek(ApSubBitmapSource *source, int64_t target_us);
AP_HEVC_API int32_t ap_sub_bitmap_read(ApSubBitmapSource *source, ApDvdSubtitleSink sink, void *cb_opaque);
AP_HEVC_API int32_t ap_sub_text_read(ApSubBitmapSource *source, ApSubTextCallback on_event, void *cb_opaque);
AP_HEVC_API void ap_sub_bitmap_close(ApSubBitmapSource *source);

/* 仅解码音频流的 FFmpeg 伴随输出源：配合硬件视频解码器播放蓝光 TrueHD/DTS/AC-3/E-AC-3/多声道 LPCM 等系统不支持的音轨。 */
typedef struct ApAudioSource ApAudioSource;
AP_HEVC_API int32_t ap_audio_open(ApDvdRead read, ApDvdSeek seek, void *opaque, int32_t preferred_ordinal,
                                  ApAudioSource **output);
AP_HEVC_API int32_t ap_audio_track_count(const ApAudioSource *source);
AP_HEVC_API int32_t ap_audio_get_track(const ApAudioSource *source, int32_t ordinal, ApMediaAudioTrack *track);
AP_HEVC_API int32_t ap_audio_selected_stream(const ApAudioSource *source);
AP_HEVC_API int32_t ap_audio_select(ApAudioSource *source, int32_t stream_index);
AP_HEVC_API int32_t ap_audio_seek(ApAudioSource *source, int64_t target_us);
AP_HEVC_API int32_t ap_audio_read_pcm(ApAudioSource *source, ApDvdAudio sink, void *cb_opaque);
AP_HEVC_API const char *ap_audio_last_error(const ApAudioSource *source);
AP_HEVC_API void ap_audio_close(ApAudioSource *source);

#if defined(__cplusplus)
}
#endif
#endif
