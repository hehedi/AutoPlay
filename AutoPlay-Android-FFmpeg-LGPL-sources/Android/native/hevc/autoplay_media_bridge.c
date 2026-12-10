#include "autoplay_hevc.h"

#include <libavcodec/avcodec.h>
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/common.h>
#include <libavutil/dict.h>
#include <libavutil/display.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/mem.h>
#include <libavutil/rational.h>
#include <libswresample/swresample.h>

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 复用 autoplay_hevc.c 中的同一视频帧转换与 ANativeWindow 提交路径。 */
extern ApHevcDecoder *ap_internal_alloc_decoder_from_stream(const AVStream *stream, char *err_buf, size_t err_cap);
extern int32_t ap_internal_send_avpacket(ApHevcDecoder *decoder, const AVPacket *packet);
extern AVFrame *ap_internal_frame(ApHevcDecoder *decoder);
extern void ap_internal_set_frame_available(ApHevcDecoder *decoder, bool available);
extern int32_t ap_internal_set_error(ApHevcDecoder *decoder, int32_t code, const char *msg, int native_err);

enum {
    AP_MEDIA_IO_BUFFER = 65536,
    AP_MEDIA_VIDEO_QUEUE = 16,
    AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES = 8192
};

struct ApMediaSource {
    AVFormatContext *format;
    AVIOContext *io;
    ApHevcDecoder *video;
    AVPacket *packet;
    AVFrame *queued[AP_MEDIA_VIDEO_QUEUE];
    unsigned queue_head;
    unsigned queue_count;

    int video_stream;
    int audio_stream;
    int audio_stream_pair; /* 多单声道相机容器（如 Sony FX6 MXF 4×1ch PCM）的第二声道流 */
    AVCodecContext *audio_codec;
    AVCodecContext *audio_codec_pair;
    AVFrame *audio_frame;
    AVFrame *audio_frame_pair;
    struct SwrContext *swr;
    int swr_in_rate;
    enum AVSampleFormat swr_in_fmt;
    AVChannelLayout swr_in_layout;
    ApDvdAudio audio_sink;
    void *audio_opaque;
    int16_t audio_scratch[AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES * 2];
    int16_t mono_left[AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES];
    int mono_left_frames;
    int64_t mono_left_pts;
    int16_t mono_right[AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES];
    int mono_right_frames;

    int64_t origin_us;
    int64_t last_video_pts_us;
    int64_t duration_us;
    int32_t rotation_degrees;
    bool drained;
    char error[192];
};

static int32_t compute_stream_rotation(const AVStream *stream)
{
    const AVPacketSideData *sd = av_packet_side_data_get(
        stream->codecpar->coded_side_data,
        stream->codecpar->nb_coded_side_data,
        AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 9 * (int)sizeof(int32_t))
        return 0;
    double theta = av_display_rotation_get((const int32_t *)sd->data);
    if (isnan(theta)) return 0;
    /* FFmpeg 返回逆时针角度，转换为顺时针 0/90/180/270。 */
    int deg = (int)llround(-theta) % 360;
    if (deg < 0) deg += 360;
    if (deg >= 45 && deg < 135) return 90;
    if (deg >= 135 && deg < 225) return 180;
    if (deg >= 225 && deg < 315) return 270;
    return 0;
}

static bool open_custom_avformat(ApDvdRead read_cb, ApDvdSeek seek_cb, void *opaque,
                                 AVFormatContext **out_fmt, AVIOContext **out_io,
                                 int64_t max_analyze_us, char *err_buf, size_t err_cap)
{
    *out_fmt = NULL;
    *out_io = NULL;
    uint8_t *io_buf = av_malloc(AP_MEDIA_IO_BUFFER);
    if (!io_buf) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Out of memory allocating AVIO buffer");
        return false;
    }
    AVIOContext *io = avio_alloc_context(io_buf, AP_MEDIA_IO_BUFFER, 0, opaque, read_cb, NULL, seek_cb);
    if (!io) {
        av_free(io_buf);
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Failed to allocate AVIO context");
        return false;
    }
    AVFormatContext *fmt = avformat_alloc_context();
    if (!fmt) {
        av_freep(&io->buffer);
        avio_context_free(&io);
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Failed to allocate AVFormat context");
        return false;
    }
    fmt->pb = io;
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (max_analyze_us > 0) {
        fmt->max_analyze_duration = max_analyze_us;
        fmt->probesize = 4 * 1024 * 1024;
    } else {
        /* 4K UHD 蓝光原盘码率可达 80~100 Mbps，适当放宽探测窗口确保 HEVC/TrueHD/PCM/PGS 流探测完整。 */
        fmt->max_analyze_duration = 6000000;
        fmt->probesize = 10 * 1024 * 1024;
    }
    int status = avformat_open_input(&fmt, NULL, NULL, NULL);
    if (status < 0) {
        char msg[AV_ERROR_MAX_STRING_SIZE] = { 0 };
        av_strerror(status, msg, sizeof(msg));
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Open container failed: %s (%d)", msg, status);
        av_freep(&io->buffer);
        avio_context_free(&io);
        return false;
    }
    status = avformat_find_stream_info(fmt, NULL);
    if (status < 0) {
        char msg[AV_ERROR_MAX_STRING_SIZE] = { 0 };
        av_strerror(status, msg, sizeof(msg));
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Probe container streams failed: %s (%d)", msg, status);
        avformat_close_input(&fmt);
        av_freep(&io->buffer);
        avio_context_free(&io);
        return false;
    }
    *out_fmt = fmt;
    *out_io = io;
    return true;
}

static inline int16_t clamp_float_to_s16(float v)
{
    if (isnan(v)) return 0;
    if (v >= 1.0f) return 32767;
    if (v <= -1.0f) return -32768;
    return (int16_t)(v * 32767.0f);
}

static float read_sample_f32(const AVFrame *f, int ch, int i)
{
    int channels = f->ch_layout.nb_channels;
    if (channels <= 0) return 0.0f;
    if (ch >= channels) ch = channels - 1;
    switch ((enum AVSampleFormat)f->format) {
    case AV_SAMPLE_FMT_FLTP:
        return ((const float *)f->extended_data[ch])[i];
    case AV_SAMPLE_FMT_FLT:
        return ((const float *)f->data[0])[i * channels + ch];
    case AV_SAMPLE_FMT_DBLP:
        return (float)((const double *)f->extended_data[ch])[i];
    case AV_SAMPLE_FMT_DBL:
        return (float)((const double *)f->data[0])[i * channels + ch];
    case AV_SAMPLE_FMT_S16P:
        return ((const int16_t *)f->extended_data[ch])[i] / 32768.0f;
    case AV_SAMPLE_FMT_S16:
        return ((const int16_t *)f->data[0])[i * channels + ch] / 32768.0f;
    case AV_SAMPLE_FMT_S32P:
        return (float)(((const int32_t *)f->extended_data[ch])[i] / 2147483648.0);
    case AV_SAMPLE_FMT_S32:
        return (float)(((const int32_t *)f->data[0])[i * channels + ch] / 2147483648.0);
    case AV_SAMPLE_FMT_U8P:
        return (((int)f->extended_data[ch][i]) - 128) / 128.0f;
    case AV_SAMPLE_FMT_U8:
        return (((int)f->data[0][i * channels + ch]) - 128) / 128.0f;
    default:
        return 0.0f;
    }
}

static bool ensure_swr_stereo(ApMediaSource *src, const AVFrame *frame)
{
    AVChannelLayout in_layout = { 0 };
    if (frame->ch_layout.nb_channels <= 0) return false;
    if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
        av_channel_layout_default(&in_layout, frame->ch_layout.nb_channels);
    } else if (av_channel_layout_copy(&in_layout, &frame->ch_layout) < 0) {
        return false;
    }

    if (src->swr &&
        src->swr_in_rate == frame->sample_rate &&
        src->swr_in_fmt == (enum AVSampleFormat)frame->format &&
        av_channel_layout_compare(&src->swr_in_layout, &in_layout) == 0) {
        av_channel_layout_uninit(&in_layout);
        return true;
    }

    swr_free(&src->swr);
    av_channel_layout_uninit(&src->swr_in_layout);
    AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&src->swr, &out_layout, AV_SAMPLE_FMT_S16, frame->sample_rate,
                            &in_layout, (enum AVSampleFormat)frame->format, frame->sample_rate, 0, NULL) < 0 ||
        !src->swr || swr_init(src->swr) < 0) {
        swr_free(&src->swr);
        av_channel_layout_uninit(&in_layout);
        return false;
    }
    src->swr_in_rate = frame->sample_rate;
    src->swr_in_fmt = (enum AVSampleFormat)frame->format;
    src->swr_in_layout = in_layout;
    return true;
}

static void emit_stereo_pcm(ApMediaSource *src, const AVFrame *frame, const AVStream *stream)
{
    if (!src->audio_sink || frame->nb_samples <= 0 || frame->sample_rate <= 0)
        return;
    int64_t pts_us = 0;
    int64_t raw_pts = frame->best_effort_timestamp;
    if (raw_pts != AV_NOPTS_VALUE) {
        int64_t abs_us = av_rescale_q(raw_pts, stream->time_base, AV_TIME_BASE_Q);
        if (src->origin_us == AV_NOPTS_VALUE) src->origin_us = abs_us;
        pts_us = abs_us - src->origin_us;
        if (pts_us < 0) pts_us = 0;
    }

    /* 优先使用 libswresample 进行标准 ITU 多声道下混与高精度格式转换（TrueHD/DTS/EAC3/PCM24/FLAC/Opus）。 */
    if (frame->nb_samples <= AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES && ensure_swr_stereo(src, frame)) {
        uint8_t *out_planes[1] = { (uint8_t *)src->audio_scratch };
        int converted = swr_convert(src->swr, out_planes, AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES,
                                    (const uint8_t *const *)frame->extended_data, frame->nb_samples);
        if (converted > 0) {
            src->audio_sink(src->audio_opaque, src->audio_scratch, converted, frame->sample_rate, 2, pts_us);
            return;
        }
    }

    int channels = frame->ch_layout.nb_channels;
    int total = frame->nb_samples;
    int offset = 0;
    while (offset < total) {
        int chunk = total - offset;
        if (chunk > AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES) chunk = AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES;
        for (int i = 0; i < chunk; i++) {
            int idx = offset + i;
            float left = read_sample_f32(frame, 0, idx);
            float right = channels >= 2 ? read_sample_f32(frame, 1, idx) : left;
            if (channels >= 6) {
                float center = read_sample_f32(frame, 2, idx) * 0.707f;
                float sl = read_sample_f32(frame, 4, idx) * 0.5f;
                float sr = read_sample_f32(frame, 5, idx) * 0.5f;
                left = (left + center + sl) * 0.707f;
                right = (right + center + sr) * 0.707f;
            }
            src->audio_scratch[i * 2] = clamp_float_to_s16(left);
            src->audio_scratch[i * 2 + 1] = clamp_float_to_s16(right);
        }
        int64_t chunk_pts = pts_us + av_rescale_q(offset, (AVRational){ 1, frame->sample_rate }, AV_TIME_BASE_Q);
        src->audio_sink(src->audio_opaque, src->audio_scratch, chunk, frame->sample_rate, 2, chunk_pts);
        offset += chunk;
    }
}

static void flush_paired_mono_pcm(ApMediaSource *src, int sample_rate)
{
    if (!src->audio_sink || sample_rate <= 0) return;
    int count = src->mono_left_frames < src->mono_right_frames ? src->mono_left_frames : src->mono_right_frames;
    if (count <= 0) return;
    for (int i = 0; i < count; i++) {
        src->audio_scratch[i * 2] = src->mono_left[i];
        src->audio_scratch[i * 2 + 1] = src->mono_right[i];
    }
    src->audio_sink(src->audio_opaque, src->audio_scratch, count, sample_rate, 2, src->mono_left_pts);
    int rem_l = src->mono_left_frames - count;
    int rem_r = src->mono_right_frames - count;
    if (rem_l > 0) memmove(src->mono_left, src->mono_left + count, (size_t)rem_l * sizeof(int16_t));
    if (rem_r > 0) memmove(src->mono_right, src->mono_right + count, (size_t)rem_r * sizeof(int16_t));
    src->mono_left_frames = rem_l;
    src->mono_right_frames = rem_r;
    src->mono_left_pts += av_rescale_q(count, (AVRational){ 1, sample_rate }, AV_TIME_BASE_Q);
}

static void decode_media_audio_packet(ApMediaSource *src, int stream_idx, const AVPacket *pkt)
{
    if (!src->audio_sink) return;
    bool is_pair = (stream_idx == src->audio_stream_pair && src->audio_codec_pair != NULL);
    AVCodecContext *codec = is_pair ? src->audio_codec_pair : src->audio_codec;
    AVFrame *frame = is_pair ? src->audio_frame_pair : src->audio_frame;
    if (!codec || !frame) return;
    if (avcodec_send_packet(codec, pkt) < 0) return;
    const AVStream *stream = src->format->streams[stream_idx];
    while (avcodec_receive_frame(codec, frame) == 0) {
        if (src->audio_codec_pair != NULL) {
            int64_t pts_us = 0;
            if (frame->best_effort_timestamp != AV_NOPTS_VALUE) {
                int64_t abs_us = av_rescale_q(frame->best_effort_timestamp, stream->time_base, AV_TIME_BASE_Q);
                if (src->origin_us == AV_NOPTS_VALUE) src->origin_us = abs_us;
                pts_us = abs_us - src->origin_us;
                if (pts_us < 0) pts_us = 0;
            }
            int16_t *dst = is_pair ? src->mono_right : src->mono_left;
            int *dst_len = is_pair ? &src->mono_right_frames : &src->mono_left_frames;
            if (!is_pair && *dst_len == 0) src->mono_left_pts = pts_us;
            int avail = AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES - *dst_len;
            int take = frame->nb_samples < avail ? frame->nb_samples : avail;
            for (int i = 0; i < take; i++)
                dst[*dst_len + i] = clamp_float_to_s16(read_sample_f32(frame, 0, i));
            *dst_len += take;
            flush_paired_mono_pcm(src, frame->sample_rate);
        } else {
            emit_stereo_pcm(src, frame, stream);
        }
        av_frame_unref(frame);
    }
}

int32_t ap_media_open(ApDvdRead read, ApDvdSeek seek, void *opaque, int32_t video_only, ApMediaSource **output)
{
    if (!read || !seek || !output) return AP_HEVC_INVALID;
    *output = NULL;
    ApMediaSource *src = av_mallocz(sizeof(*src));
    if (!src) return AP_HEVC_MEMORY;
    src->video_stream = -1;
    src->audio_stream = -1;
    src->audio_stream_pair = -1;
    src->origin_us = AV_NOPTS_VALUE;
    src->last_video_pts_us = AV_NOPTS_VALUE;

    if (!open_custom_avformat(read, seek, opaque, &src->format, &src->io, 0, src->error, sizeof(src->error))) {
        ap_media_close(src);
        return AP_HEVC_CODEC;
    }

    /* 优先选择非封面图、最高分辨率的主视频轨（跳过 4K UHD 蓝光次级杜比视界增强层 PID 0x1015）。 */
    int64_t best_pixels = -1;
    for (unsigned i = 0; i < src->format->nb_streams; i++) {
        AVStream *st = src->format->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) continue;
        if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) continue;
        if (!avcodec_find_decoder(st->codecpar->codec_id)) continue;
        int64_t pixels = (int64_t)st->codecpar->width * (int64_t)st->codecpar->height;
        /* 蓝光标准主视频固定在 PID 0x1011，次级 DV 增强层固定在 PID 0x1015。 */
        if (st->id == 0x1011) pixels += INT64_C(1) << 40;
        else if (st->id >= 0x1012 && st->id <= 0x101f && best_pixels >= 0) continue;
        if (st->disposition & AV_DISPOSITION_DEFAULT) pixels += 1;
        if (src->video_stream < 0 || pixels > best_pixels) {
            src->video_stream = (int)i;
            best_pixels = pixels;
        }
    }
    if (src->video_stream < 0) {
        ap_media_close(src);
        return AP_HEVC_CODEC;
    }

    AVStream *vst = src->format->streams[src->video_stream];
    src->video = ap_internal_alloc_decoder_from_stream(vst, src->error, sizeof(src->error));
    if (!src->video) {
        ap_media_close(src);
        return AP_HEVC_CODEC;
    }
    src->rotation_degrees = compute_stream_rotation(vst);
    if (src->format->duration != AV_NOPTS_VALUE && src->format->duration > 0)
        src->duration_us = src->format->duration;
    else if (vst->duration != AV_NOPTS_VALUE && vst->duration > 0)
        src->duration_us = av_rescale_q(vst->duration, vst->time_base, AV_TIME_BASE_Q);

    if (!video_only) {
        for (unsigned i = 0; i < src->format->nb_streams; i++) {
            AVStream *st = src->format->streams[i];
            if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
            const AVCodec *ac = avcodec_find_decoder(st->codecpar->codec_id);
            if (!ac) continue;
            AVCodecContext *actx = avcodec_alloc_context3(ac);
            if (!actx) break;
            if (avcodec_parameters_to_context(actx, st->codecpar) >= 0 && avcodec_open2(actx, ac, NULL) >= 0) {
                src->audio_stream = (int)i;
                src->audio_codec = actx;
                src->audio_frame = av_frame_alloc();
                break;
            }
            avcodec_free_context(&actx);
        }
        /* 若主音轨是单声道且紧随同采样率单声道轨（如 Sony FX6 MXF 的 4×1ch PCM24），自动配对为立体声 L/R。 */
        if (src->audio_stream >= 0 && src->audio_codec &&
            src->format->streams[src->audio_stream]->codecpar->ch_layout.nb_channels == 1) {
            int base_rate = src->format->streams[src->audio_stream]->codecpar->sample_rate;
            for (unsigned i = (unsigned)src->audio_stream + 1; i < src->format->nb_streams; i++) {
                AVStream *st = src->format->streams[i];
                if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
                if (st->codecpar->ch_layout.nb_channels != 1 || st->codecpar->sample_rate != base_rate) continue;
                const AVCodec *ac = avcodec_find_decoder(st->codecpar->codec_id);
                if (!ac) continue;
                AVCodecContext *actx = avcodec_alloc_context3(ac);
                if (!actx) break;
                if (avcodec_parameters_to_context(actx, st->codecpar) >= 0 && avcodec_open2(actx, ac, NULL) >= 0) {
                    src->audio_stream_pair = (int)i;
                    src->audio_codec_pair = actx;
                    src->audio_frame_pair = av_frame_alloc();
                    break;
                }
                avcodec_free_context(&actx);
            }
        }
    }

    /* 丢弃无关流（例如 Sony rtmd、SMPTE 436M anc 与未选中轨道），减少 I/O 负担。 */
    for (unsigned i = 0; i < src->format->nb_streams; i++) {
        int idx = (int)i;
        if (idx != src->video_stream && idx != src->audio_stream && idx != src->audio_stream_pair)
            src->format->streams[i]->discard = AVDISCARD_ALL;
    }

    src->packet = av_packet_alloc();
    if (!src->packet) {
        ap_media_close(src);
        return AP_HEVC_MEMORY;
    }

    *output = src;
    return AP_HEVC_OK;
}

int32_t ap_media_get_info(const ApMediaSource *source, ApMediaInfo *info)
{
    if (!source || !info || source->video_stream < 0) return AP_HEVC_INVALID;
    memset(info, 0, sizeof(*info));
    const AVStream *vst = source->format->streams[source->video_stream];
    info->width = vst->codecpar->width;
    info->height = vst->codecpar->height;
    info->rotation_degrees = source->rotation_degrees;
    info->duration_us = source->duration_us;
    const char *vname = ap_hevc_decoder_name(source->video);
    if (vname) snprintf(info->video_codec, sizeof(info->video_codec), "%s", vname);
    if (source->audio_stream >= 0 && source->audio_codec) {
        const AVStream *ast = source->format->streams[source->audio_stream];
        info->has_audio = 1;
        info->audio_sample_rate = ast->codecpar->sample_rate;
        info->audio_channels = source->audio_codec_pair ? 2 : ast->codecpar->ch_layout.nb_channels;
        if (source->audio_codec->codec && source->audio_codec->codec->name)
            snprintf(info->audio_codec, sizeof(info->audio_codec), "%s", source->audio_codec->codec->name);
    }
    return AP_HEVC_OK;
}

int32_t ap_media_get_audio_track_count(const ApMediaSource *source)
{
    if (!source || !source->format) return 0;
    int32_t count = 0;
    for (unsigned i = 0; i < source->format->nb_streams; i++) {
        const AVStream *st = source->format->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && avcodec_find_decoder(st->codecpar->codec_id))
            count++;
    }
    return count;
}

int32_t ap_media_get_audio_track(const ApMediaSource *source, int32_t ordinal, ApMediaAudioTrack *track)
{
    if (!source || !source->format || !track || ordinal < 0) return 0;
    int32_t seen = 0;
    for (unsigned i = 0; i < source->format->nb_streams; i++) {
        const AVStream *st = source->format->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        const AVCodec *ac = avcodec_find_decoder(st->codecpar->codec_id);
        if (!ac) continue;
        if (seen++ != ordinal) continue;
        memset(track, 0, sizeof(*track));
        track->stream_index = (int32_t)i;
        track->sample_rate = st->codecpar->sample_rate;
        track->channels = st->codecpar->ch_layout.nb_channels;
        track->is_default = (st->disposition & AV_DISPOSITION_DEFAULT) ? 1 : 0;
        if (ac->name) snprintf(track->codec_name, sizeof(track->codec_name), "%s", ac->name);
        const AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
        if (lang && lang->value) snprintf(track->language, sizeof(track->language), "%s", lang->value);
        const AVDictionaryEntry *title = av_dict_get(st->metadata, "title", NULL, 0);
        if (title && title->value) snprintf(track->title, sizeof(track->title), "%s", title->value);
        return 1;
    }
    return 0;
}

int32_t ap_media_select_audio(ApMediaSource *source, int32_t stream_index)
{
    if (!source || !source->format || stream_index < 0 || (unsigned)stream_index >= source->format->nb_streams)
        return AP_HEVC_INVALID;
    AVStream *st = source->format->streams[stream_index];
    if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) return AP_HEVC_INVALID;
    const AVCodec *ac = avcodec_find_decoder(st->codecpar->codec_id);
    if (!ac) return AP_HEVC_CODEC;
    AVCodecContext *actx = avcodec_alloc_context3(ac);
    if (!actx) return AP_HEVC_MEMORY;
    if (avcodec_parameters_to_context(actx, st->codecpar) < 0 || avcodec_open2(actx, ac, NULL) < 0) {
        avcodec_free_context(&actx);
        return AP_HEVC_CODEC;
    }
    if (!source->audio_frame) source->audio_frame = av_frame_alloc();
    if (!source->audio_frame) {
        avcodec_free_context(&actx);
        return AP_HEVC_MEMORY;
    }
    avcodec_free_context(&source->audio_codec);
    avcodec_free_context(&source->audio_codec_pair);
    av_frame_free(&source->audio_frame_pair);
    swr_free(&source->swr);
    av_channel_layout_uninit(&source->swr_in_layout);
    source->audio_stream = stream_index;
    source->audio_stream_pair = -1;
    source->audio_codec = actx;
    source->mono_left_frames = 0;
    source->mono_right_frames = 0;
    for (unsigned i = 0; i < source->format->nb_streams; i++) {
        int idx = (int)i;
        source->format->streams[i]->discard =
            (idx == source->video_stream || idx == source->audio_stream) ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }
    return AP_HEVC_OK;
}

int32_t ap_media_set_output_size(ApMediaSource *source, int32_t max_width, int32_t max_height)
{
    return source ? ap_hevc_set_output_size(source->video, max_width, max_height) : AP_HEVC_INVALID;
}

int32_t ap_media_bind_audio(ApMediaSource *source, ApDvdAudio sink, void *opaque)
{
    if (!source || !source->audio_codec) return 0;
    source->audio_sink = sink;
    source->audio_opaque = opaque;
    return 1;
}

int32_t ap_media_set_surface(ApMediaSource *source, void *env, void *surface)
{
    return source ? ap_hevc_set_surface(source->video, env, surface) : AP_HEVC_INVALID;
}

static int32_t media_next_frame(ApMediaSource *src, ApHevcFrame *frame)
{
    AVStream *vst = src->format->streams[src->video_stream];
    for (int attempt = 0; attempt < 8192; attempt++) {
        int32_t received = ap_hevc_receive(src->video, frame);
        if (received == AP_HEVC_OK) {
            int64_t ts_us;
            if (frame->pts_us != AV_NOPTS_VALUE) {
                int64_t abs_us = av_rescale_q(frame->pts_us, vst->time_base, AV_TIME_BASE_Q);
                if (src->origin_us == AV_NOPTS_VALUE) src->origin_us = abs_us;
                ts_us = abs_us - src->origin_us;
                if (ts_us < 0) ts_us = 0;
            } else if (src->last_video_pts_us != AV_NOPTS_VALUE) {
                AVRational fps = av_guess_frame_rate(src->format, vst, ap_internal_frame(src->video));
                int64_t step = (fps.num > 0 && fps.den > 0) ? av_rescale_q(1, av_inv_q(fps), AV_TIME_BASE_Q) : 33333;
                ts_us = src->last_video_pts_us + step;
            } else {
                ts_us = 0;
            }
            src->last_video_pts_us = ts_us;
            frame->pts_us = ts_us;
            return AP_HEVC_OK;
        }
        if (received != AP_HEVC_AGAIN) return received;
        if (src->drained) return AP_HEVC_EOS;

        int read = av_read_frame(src->format, src->packet);
        if (read == AVERROR_EOF) {
            src->drained = true;
            if (src->audio_codec) decode_media_audio_packet(src, src->audio_stream, NULL);
            if (src->audio_codec_pair) decode_media_audio_packet(src, src->audio_stream_pair, NULL);
            int32_t sent = ap_internal_send_avpacket(src->video, NULL);
            if (sent < 0) return sent;
            continue;
        }
        if (read < 0) return ap_internal_set_error(src->video, AP_HEVC_CODEC, "Container read packet failed", read);

        int idx = src->packet->stream_index;
        int32_t send = AP_HEVC_OK;
        if (idx == src->video_stream) {
            send = ap_internal_send_avpacket(src->video, src->packet);
        } else if (idx == src->audio_stream || idx == src->audio_stream_pair) {
            decode_media_audio_packet(src, idx, src->packet);
        }
        av_packet_unref(src->packet);
        if (send < 0 && send != AP_HEVC_AGAIN) return send;
    }
    return ap_internal_set_error(src->video, AP_HEVC_CODEC, "Container did not yield video frame within packet budget", 0);
}

int32_t ap_media_queue_next(ApMediaSource *source, ApHevcFrame *frame)
{
    if (!source || !frame || source->queue_count >= AP_MEDIA_VIDEO_QUEUE) return AP_HEVC_INVALID;
    int32_t status = media_next_frame(source, frame);
    if (status != AP_HEVC_OK) return status;
    unsigned slot = (source->queue_head + source->queue_count) % AP_MEDIA_VIDEO_QUEUE;
    AVFrame *hold = source->queued[slot];
    if (!hold) hold = source->queued[slot] = av_frame_alloc();
    if (!hold) return AP_HEVC_MEMORY;
    av_frame_move_ref(hold, ap_internal_frame(source->video));
    ap_internal_set_frame_available(source->video, false);
    source->queue_count++;
    return AP_HEVC_OK;
}

int32_t ap_media_queue_pop(ApMediaSource *source, int32_t present)
{
    if (!source || source->queue_count == 0) return AP_HEVC_INVALID;
    AVFrame *hold = source->queued[source->queue_head];
    source->queue_head = (source->queue_head + 1) % AP_MEDIA_VIDEO_QUEUE;
    source->queue_count--;
    if (!present) {
        av_frame_unref(hold);
        return AP_HEVC_OK;
    }
    AVFrame *dst = ap_internal_frame(source->video);
    av_frame_unref(dst);
    av_frame_move_ref(dst, hold);
    ap_internal_set_frame_available(source->video, true);
    return ap_hevc_present(source->video);
}

int32_t ap_media_copy_rgba(ApMediaSource *source, uint8_t *rgba, int32_t stride, size_t capacity)
{
    if (!source || source->queue_count == 0) return AP_HEVC_INVALID;
    AVFrame *hold = source->queued[source->queue_head];
    source->queue_head = (source->queue_head + 1) % AP_MEDIA_VIDEO_QUEUE;
    source->queue_count--;
    AVFrame *dst = ap_internal_frame(source->video);
    av_frame_unref(dst);
    av_frame_move_ref(dst, hold);
    ap_internal_set_frame_available(source->video, true);
    return ap_hevc_copy_rgba(source->video, rgba, stride, capacity);
}

int32_t ap_media_seek(ApMediaSource *source, int64_t target_us)
{
    if (!source || target_us < 0) return AP_HEVC_INVALID;
    AVStream *vst = source->format->streams[source->video_stream];
    int64_t abs_us = (source->origin_us == AV_NOPTS_VALUE ? 0 : source->origin_us) + target_us;
    int64_t ts = av_rescale_q(abs_us, AV_TIME_BASE_Q, vst->time_base);
    int res = av_seek_frame(source->format, source->video_stream, ts, AVSEEK_FLAG_BACKWARD);
    if (res < 0)
        res = avformat_seek_file(source->format, -1, INT64_MIN, abs_us, abs_us, 0);
    if (res < 0)
        return ap_internal_set_error(source->video, AP_HEVC_CODEC, "Container seek failed", res);

    for (unsigned i = 0; i < AP_MEDIA_VIDEO_QUEUE; i++)
        if (source->queued[i]) av_frame_unref(source->queued[i]);
    source->queue_head = source->queue_count = 0;
    ap_hevc_flush(source->video);
    if (source->audio_codec) avcodec_flush_buffers(source->audio_codec);
    if (source->audio_codec_pair) avcodec_flush_buffers(source->audio_codec_pair);
    if (source->audio_frame) av_frame_unref(source->audio_frame);
    if (source->audio_frame_pair) av_frame_unref(source->audio_frame_pair);
    source->mono_left_frames = 0;
    source->mono_right_frames = 0;
    av_packet_unref(source->packet);
    source->last_video_pts_us = AV_NOPTS_VALUE;
    source->drained = false;
    return AP_HEVC_OK;
}

const char *ap_media_last_error(const ApMediaSource *source)
{
    if (!source) return "No software media source";
    const char *v = source->video ? ap_hevc_last_error(source->video) : NULL;
    return (v && v[0]) ? v : source->error;
}

void ap_media_close(ApMediaSource *source)
{
    if (!source) return;
    for (unsigned i = 0; i < AP_MEDIA_VIDEO_QUEUE; i++) av_frame_free(&source->queued[i]);
    av_packet_free(&source->packet);
    avformat_close_input(&source->format);
    if (source->io) {
        av_freep(&source->io->buffer);
        avio_context_free(&source->io);
    }
    ap_hevc_close(source->video);
    swr_free(&source->swr);
    av_channel_layout_uninit(&source->swr_in_layout);
    av_frame_free(&source->audio_frame);
    av_frame_free(&source->audio_frame_pair);
    avcodec_free_context(&source->audio_codec);
    avcodec_free_context(&source->audio_codec_pair);
    av_free(source);
}

/* =========================== 原生内嵌字幕探测 / 文本抽取 / 位图解码 =========================== */

static bool is_bitmap_subtitle_codec(enum AVCodecID id)
{
    return id == AV_CODEC_ID_HDMV_PGS_SUBTITLE ||
           id == AV_CODEC_ID_DVD_SUBTITLE ||
           id == AV_CODEC_ID_DVB_SUBTITLE ||
           id == AV_CODEC_ID_XSUB;
}

static bool is_font_attachment(const AVStream *st, const char **out_name)
{
    const AVDictionaryEntry *fn = av_dict_get(st->metadata, "filename", NULL, 0);
    const AVDictionaryEntry *mt = av_dict_get(st->metadata, "mimetype", NULL, 0);
    const char *name = fn ? fn->value : "";
    *out_name = name;
    if (mt && mt->value) {
        if (strstr(mt->value, "font") || strstr(mt->value, "truetype") || strstr(mt->value, "opentype"))
            return true;
    }
    size_t len = strlen(name);
    if (len >= 4) {
        const char *ext = name + len - 4;
        if (!strcasecmp(ext, ".ttf") || !strcasecmp(ext, ".otf") || !strcasecmp(ext, ".ttc"))
            return true;
    }
    return false;
}

int32_t ap_sub_probe(ApDvdRead read, ApDvdSeek seek, void *opaque,
                     ApSubTrackCallback on_track, ApSubFontCallback on_font, void *cb_opaque)
{
    if (!read || !seek) return AP_HEVC_INVALID;
    AVFormatContext *fmt = NULL;
    AVIOContext *io = NULL;
    char err[192] = { 0 };
    if (!open_custom_avformat(read, seek, opaque, &fmt, &io, 1500000, err, sizeof(err)))
        return AP_HEVC_CODEC;

    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        const AVStream *st = fmt->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE && on_track) {
            ApSubTrackInfo info;
            memset(&info, 0, sizeof(info));
            info.stream_index = (int32_t)i;
            info.is_bitmap = is_bitmap_subtitle_codec(st->codecpar->codec_id) ? 1 : 0;
            info.is_default = (st->disposition & AV_DISPOSITION_DEFAULT) ? 1 : 0;
            info.is_forced = (st->disposition & AV_DISPOSITION_FORCED) ? 1 : 0;
            const char *cname = avcodec_get_name(st->codecpar->codec_id);
            if (cname) snprintf(info.codec_name, sizeof(info.codec_name), "%s", cname);
            const AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
            if (lang && lang->value) snprintf(info.language, sizeof(info.language), "%s", lang->value);
            const AVDictionaryEntry *title = av_dict_get(st->metadata, "title", NULL, 0);
            if (title && title->value) snprintf(info.title, sizeof(info.title), "%s", title->value);
            on_track(cb_opaque, &info, st->codecpar->extradata, st->codecpar->extradata_size);
        } else if (st->codecpar->codec_type == AVMEDIA_TYPE_ATTACHMENT && on_font &&
                   st->codecpar->extradata && st->codecpar->extradata_size > 0 &&
                   st->codecpar->extradata_size <= 24 * 1024 * 1024) {
            const char *fname = NULL;
            if (is_font_attachment(st, &fname))
                on_font(cb_opaque, fname, st->codecpar->extradata, st->codecpar->extradata_size);
        }
    }

    avformat_close_input(&fmt);
    av_freep(&io->buffer);
    avio_context_free(&io);
    return AP_HEVC_OK;
}

int32_t ap_sub_extract_text(ApDvdRead read, ApDvdSeek seek, void *opaque,
                            int32_t stream_index, ApSubTextCallback on_header,
                            ApSubTextCallback on_event, void *cb_opaque)
{
    if (!read || !seek || !on_event || stream_index < 0) return AP_HEVC_INVALID;
    AVFormatContext *fmt = NULL;
    AVIOContext *io = NULL;
    char err[192] = { 0 };
    if (!open_custom_avformat(read, seek, opaque, &fmt, &io, 1500000, err, sizeof(err)))
        return AP_HEVC_CODEC;

    int32_t ret = AP_HEVC_OK;
    AVCodecContext *dec = NULL;
    AVPacket *pkt = NULL;

    if ((unsigned)stream_index >= fmt->nb_streams ||
        fmt->streams[stream_index]->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE ||
        is_bitmap_subtitle_codec(fmt->streams[stream_index]->codecpar->codec_id)) {
        ret = AP_HEVC_INVALID;
        goto done;
    }

    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        if ((int32_t)i != stream_index)
            fmt->streams[i]->discard = AVDISCARD_ALL;
    }

    AVStream *st = fmt->streams[stream_index];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        ret = AP_HEVC_CODEC;
        goto done;
    }
    dec = avcodec_alloc_context3(codec);
    if (!dec || avcodec_parameters_to_context(dec, st->codecpar) < 0 || avcodec_open2(dec, codec, NULL) < 0) {
        ret = AP_HEVC_CODEC;
        goto done;
    }

    if (on_header) {
        if (dec->subtitle_header && dec->subtitle_header_size > 0)
            on_header(cb_opaque, 0, 0, dec->subtitle_header, dec->subtitle_header_size);
        else if (st->codecpar->extradata && st->codecpar->extradata_size > 0)
            on_header(cb_opaque, 0, 0, st->codecpar->extradata, st->codecpar->extradata_size);
    }

    pkt = av_packet_alloc();
    if (!pkt) {
        ret = AP_HEVC_MEMORY;
        goto done;
    }

    while (av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == stream_index) {
            AVSubtitle sub;
            memset(&sub, 0, sizeof(sub));
            int got = 0;
            if (avcodec_decode_subtitle2(dec, &sub, &got, pkt) >= 0 && got) {
                int64_t base_us = (pkt->pts != AV_NOPTS_VALUE)
                    ? av_rescale_q(pkt->pts, st->time_base, AV_TIME_BASE_Q)
                    : (sub.pts != AV_NOPTS_VALUE ? sub.pts : 0);
                int64_t start_us = base_us + (int64_t)sub.start_display_time * 1000;
                int64_t end_us;
                if (sub.end_display_time > sub.start_display_time && sub.end_display_time < 600000u)
                    end_us = base_us + (int64_t)sub.end_display_time * 1000;
                else if (pkt->duration > 0)
                    end_us = base_us + av_rescale_q(pkt->duration, st->time_base, AV_TIME_BASE_Q);
                else
                    end_us = start_us + 4000000;

                for (unsigned r = 0; r < sub.num_rects; r++) {
                    const AVSubtitleRect *rect = sub.rects[r];
                    if (!rect) continue;
                    const char *line = (rect->type == SUBTITLE_ASS && rect->ass) ? rect->ass : rect->text;
                    if (line && line[0])
                        on_event(cb_opaque, start_us, end_us, (const uint8_t *)line, (int32_t)strlen(line));
                }
                avsubtitle_free(&sub);
            }
        }
        av_packet_unref(pkt);
    }

done:
    av_packet_free(&pkt);
    avcodec_free_context(&dec);
    avformat_close_input(&fmt);
    av_freep(&io->buffer);
    avio_context_free(&io);
    return ret;
}

struct ApSubBitmapSource {
    AVFormatContext *format;
    AVIOContext *io;
    AVCodecContext *codec;
    AVPacket *packet;
    int stream_index;
    int canvas_width;
    int canvas_height;
};

int32_t ap_sub_bitmap_open(ApDvdRead read, ApDvdSeek seek, void *opaque,
                           int32_t stream_index, ApSubBitmapSource **output)
{
    if (!read || !seek || !output || stream_index < 0) return AP_HEVC_INVALID;
    *output = NULL;
    ApSubBitmapSource *src = av_mallocz(sizeof(*src));
    if (!src) return AP_HEVC_MEMORY;
    src->stream_index = stream_index;

    char err[192] = { 0 };
    if (!open_custom_avformat(read, seek, opaque, &src->format, &src->io, 1500000, err, sizeof(err))) {
        ap_sub_bitmap_close(src);
        return AP_HEVC_CODEC;
    }
    if ((unsigned)stream_index >= src->format->nb_streams ||
        src->format->streams[stream_index]->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE) {
        ap_sub_bitmap_close(src);
        return AP_HEVC_INVALID;
    }

    int fallback_w = 1920, fallback_h = 1080;
    for (unsigned i = 0; i < src->format->nb_streams; i++) {
        AVStream *st = src->format->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && st->codecpar->width > 0 && st->codecpar->height > 0) {
            fallback_w = st->codecpar->width;
            fallback_h = st->codecpar->height;
        }
        if ((int32_t)i != stream_index)
            st->discard = AVDISCARD_ALL;
    }

    AVStream *sub_st = src->format->streams[stream_index];
    src->canvas_width = sub_st->codecpar->width > 0 ? sub_st->codecpar->width : fallback_w;
    src->canvas_height = sub_st->codecpar->height > 0 ? sub_st->codecpar->height : fallback_h;

    const AVCodec *codec = avcodec_find_decoder(sub_st->codecpar->codec_id);
    if (!codec) {
        ap_sub_bitmap_close(src);
        return AP_HEVC_CODEC;
    }
    src->codec = avcodec_alloc_context3(codec);
    src->packet = av_packet_alloc();
    if (!src->codec || !src->packet ||
        avcodec_parameters_to_context(src->codec, sub_st->codecpar) < 0 ||
        avcodec_open2(src->codec, codec, NULL) < 0) {
        ap_sub_bitmap_close(src);
        return AP_HEVC_CODEC;
    }

    *output = src;
    return AP_HEVC_OK;
}

int32_t ap_sub_bitmap_seek(ApSubBitmapSource *source, int64_t target_us)
{
    if (!source || target_us < 0) return AP_HEVC_INVALID;
    AVStream *st = source->format->streams[source->stream_index];
    int64_t ts = av_rescale_q(target_us, AV_TIME_BASE_Q, st->time_base);
    int res = av_seek_frame(source->format, source->stream_index, ts, AVSEEK_FLAG_BACKWARD);
    if (res < 0)
        res = avformat_seek_file(source->format, -1, INT64_MIN, target_us, target_us, 0);
    avcodec_flush_buffers(source->codec);
    av_packet_unref(source->packet);
    return res >= 0 ? AP_HEVC_OK : AP_HEVC_CODEC;
}

int32_t ap_sub_bitmap_read(ApSubBitmapSource *source, ApDvdSubtitleSink sink, void *cb_opaque)
{
    if (!source || !sink) return AP_HEVC_INVALID;
    AVStream *st = source->format->streams[source->stream_index];
    for (int iter = 0; iter < 512; iter++) {
        int r = av_read_frame(source->format, source->packet);
        if (r == AVERROR_EOF) return AP_HEVC_EOS;
        if (r < 0) return AP_HEVC_CODEC;
        if (source->packet->stream_index != source->stream_index) {
            av_packet_unref(source->packet);
            continue;
        }
        AVSubtitle sub;
        memset(&sub, 0, sizeof(sub));
        int got = 0;
        int dec = avcodec_decode_subtitle2(source->codec, &sub, &got, source->packet);
        int64_t pkt_pts = source->packet->pts;
        int64_t pkt_dur = source->packet->duration;
        av_packet_unref(source->packet);
        if (dec < 0 || !got) continue;

        int64_t base_us = (pkt_pts != AV_NOPTS_VALUE)
            ? av_rescale_q(pkt_pts, st->time_base, AV_TIME_BASE_Q)
            : (sub.pts != AV_NOPTS_VALUE ? sub.pts : 0);
        int64_t start_us = base_us + (int64_t)sub.start_display_time * 1000;
        int64_t end_us = (sub.end_display_time > sub.start_display_time && sub.end_display_time < 600000u)
            ? base_us + (int64_t)sub.end_display_time * 1000
            : (pkt_dur > 0 ? base_us + av_rescale_q(pkt_dur, st->time_base, AV_TIME_BASE_Q) : 0);

        int cw = source->codec->width > 0 ? source->codec->width : source->canvas_width;
        int ch = source->codec->height > 0 ? source->codec->height : source->canvas_height;

        if (sub.num_rects == 0) {
            /* 空字幕帧表示清除当前屏幕上的 PGS/DVB 位图。 */
            ApDvdSubtitle clear_cue = { start_us, start_us, cw, ch, 0, 0, 0, 0 };
            sink(cb_opaque, &clear_cue, NULL);
        } else {
            /* 将同一时间戳的多区域 PGS/DVB/VobSub 位图合成为单张紧凑外接框 BGRA，防止双行/上下分区字幕被后区域覆盖丢弃。 */
            int min_x = 0, min_y = 0, max_x = 0, max_y = 0;
            int valid_count = 0;
            for (unsigned i = 0; i < sub.num_rects; i++) {
                const AVSubtitleRect *rect = sub.rects[i];
                if (!rect || rect->type != SUBTITLE_BITMAP || rect->w <= 0 || rect->h <= 0 ||
                    rect->w > 4096 || rect->h > 4096 || !rect->data[0] || !rect->data[1])
                    continue;
                int rx0 = rect->x < 0 ? 0 : rect->x;
                int ry0 = rect->y < 0 ? 0 : rect->y;
                int rx1 = rect->x + rect->w;
                int ry1 = rect->y + rect->h;
                if (rx1 <= rx0 || ry1 <= ry0) continue;
                if (valid_count == 0) {
                    min_x = rx0; min_y = ry0; max_x = rx1; max_y = ry1;
                } else {
                    if (rx0 < min_x) min_x = rx0;
                    if (ry0 < min_y) min_y = ry0;
                    if (rx1 > max_x) max_x = rx1;
                    if (ry1 > max_y) max_y = ry1;
                }
                valid_count++;
            }
            if (valid_count > 0) {
                int uw = max_x - min_x;
                int uh = max_y - min_y;
                size_t bytes = (size_t)uw * (size_t)uh * 4;
                if (uw > 0 && uh > 0 && uw <= 4096 && uh <= 4096 && bytes <= 16u * 1024u * 1024u) {
                    uint8_t *bgra = av_mallocz(bytes);
                    if (bgra) {
                        for (unsigned i = 0; i < sub.num_rects; i++) {
                            const AVSubtitleRect *rect = sub.rects[i];
                            if (!rect || rect->type != SUBTITLE_BITMAP || rect->w <= 0 || rect->h <= 0 ||
                                rect->w > 4096 || rect->h > 4096 || !rect->data[0] || !rect->data[1])
                                continue;
                            const uint32_t *pal = (const uint32_t *)rect->data[1];
                            for (int y = 0; y < rect->h; y++) {
                                int dy = rect->y + y - min_y;
                                if (dy < 0 || dy >= uh) continue;
                                const uint8_t *src_row = rect->data[0] + (size_t)y * (size_t)rect->linesize[0];
                                uint8_t *dst_row = bgra + (size_t)dy * (size_t)uw * 4;
                                for (int x = 0; x < rect->w; x++) {
                                    int dx = rect->x + x - min_x;
                                    if (dx < 0 || dx >= uw) continue;
                                    uint32_t c = pal[src_row[x]];
                                    uint32_t sa = (c >> 24) & 0xFFu;
                                    if (sa == 0) continue;
                                    uint32_t sr = ((c >> 16) & 0xFFu);
                                    uint32_t sg = ((c >> 8) & 0xFFu);
                                    uint32_t sb = (c & 0xFFu);
                                    uint32_t pb = (sb * sa + 127u) / 255u;
                                    uint32_t pg = (sg * sa + 127u) / 255u;
                                    uint32_t pr = (sr * sa + 127u) / 255u;
                                    uint8_t *px = dst_row + (size_t)dx * 4;
                                    if (sa == 255u || px[3] == 0) {
                                        px[0] = (uint8_t)pb;
                                        px[1] = (uint8_t)pg;
                                        px[2] = (uint8_t)pr;
                                        px[3] = (uint8_t)sa;
                                    } else {
                                        uint32_t inv = 255u - sa;
                                        px[0] = (uint8_t)(pb + (px[0] * inv + 127u) / 255u);
                                        px[1] = (uint8_t)(pg + (px[1] * inv + 127u) / 255u);
                                        px[2] = (uint8_t)(pr + (px[2] * inv + 127u) / 255u);
                                        px[3] = (uint8_t)(sa + (px[3] * inv + 127u) / 255u);
                                    }
                                }
                            }
                        }
                        ApDvdSubtitle cue = { start_us, end_us, cw, ch, min_x, min_y, uw, uh };
                        sink(cb_opaque, &cue, bgra);
                        av_free(bgra);
                    }
                }
            }
        }
        avsubtitle_free(&sub);
        return AP_HEVC_OK;
    }
    return AP_HEVC_AGAIN;
}

int32_t ap_sub_text_read(ApSubBitmapSource *source, ApSubTextCallback on_event, void *cb_opaque)
{
    if (!source || !on_event) return AP_HEVC_INVALID;
    AVStream *st = source->format->streams[source->stream_index];
    for (int iter = 0; iter < 512; iter++) {
        int r = av_read_frame(source->format, source->packet);
        if (r == AVERROR_EOF) return AP_HEVC_EOS;
        if (r < 0) return AP_HEVC_CODEC;
        if (source->packet->stream_index != source->stream_index) {
            av_packet_unref(source->packet);
            continue;
        }
        AVSubtitle sub;
        memset(&sub, 0, sizeof(sub));
        int got = 0;
        int dec = avcodec_decode_subtitle2(source->codec, &sub, &got, source->packet);
        int64_t pkt_pts = source->packet->pts;
        int64_t pkt_dur = source->packet->duration;
        av_packet_unref(source->packet);
        if (dec < 0 || !got) continue;

        int64_t base_us = (pkt_pts != AV_NOPTS_VALUE)
            ? av_rescale_q(pkt_pts, st->time_base, AV_TIME_BASE_Q)
            : (sub.pts != AV_NOPTS_VALUE ? sub.pts : 0);
        int64_t start_us = base_us + (int64_t)sub.start_display_time * 1000;
        int64_t end_us;
        if (sub.end_display_time > sub.start_display_time && sub.end_display_time < 600000u)
            end_us = base_us + (int64_t)sub.end_display_time * 1000;
        else if (pkt_dur > 0)
            end_us = base_us + av_rescale_q(pkt_dur, st->time_base, AV_TIME_BASE_Q);
        else
            end_us = start_us + 4000000;

        for (unsigned i = 0; i < sub.num_rects; i++) {
            const AVSubtitleRect *rect = sub.rects[i];
            if (!rect) continue;
            const char *line = (rect->type == SUBTITLE_ASS && rect->ass) ? rect->ass : rect->text;
            if (line && line[0])
                on_event(cb_opaque, start_us, end_us, (const uint8_t *)line, (int32_t)strlen(line));
        }
        avsubtitle_free(&sub);
        return AP_HEVC_OK;
    }
    return AP_HEVC_AGAIN;
}

void ap_sub_bitmap_close(ApSubBitmapSource *source)
{
    if (!source) return;
    av_packet_free(&source->packet);
    avcodec_free_context(&source->codec);
    avformat_close_input(&source->format);
    if (source->io) {
        av_freep(&source->io->buffer);
        avio_context_free(&source->io);
    }
    av_free(source);
}

/* =========================================================================
 * 仅音频伴随解码器（ApAudioSource）：硬解视频 + FFmpeg 软解蓝光/MKV 音轨
 * 支持 TrueHD/MLP、DTS/DTS-HD、AC-3/E-AC-3、多声道/96kHz Blu-ray LPCM、FLAC 等，
 * 通过 libswresample 混音至立体声 S16LE（≤48kHz）并附带对齐视频原点的 PTS。
 * ========================================================================= */
struct ApAudioSource {
    AVFormatContext *format;
    AVIOContext *io;
    AVCodecContext *codec;
    AVPacket *packet;
    AVFrame *frame;
    struct SwrContext *swr;
    int swr_in_rate;
    enum AVSampleFormat swr_in_fmt;
    AVChannelLayout swr_in_layout;
    int audio_stream;
    int32_t out_rate;
    int64_t origin_us;
    int64_t last_pts_us;
    bool drained;
    char error[192];
    int16_t scratch[AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES * 2];
};

static bool audio_ensure_swr(ApAudioSource *src, const AVFrame *frame)
{
    AVChannelLayout in_layout = { 0 };
    if (frame->ch_layout.nb_channels <= 0) return false;
    if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
        av_channel_layout_default(&in_layout, frame->ch_layout.nb_channels);
    } else if (av_channel_layout_copy(&in_layout, &frame->ch_layout) < 0) {
        return false;
    }

    int target_rate = (frame->sample_rate >= 8000 && frame->sample_rate <= 48000) ? frame->sample_rate : 48000;
    if (src->swr &&
        src->swr_in_rate == frame->sample_rate &&
        src->out_rate == target_rate &&
        src->swr_in_fmt == (enum AVSampleFormat)frame->format &&
        av_channel_layout_compare(&src->swr_in_layout, &in_layout) == 0) {
        av_channel_layout_uninit(&in_layout);
        return true;
    }

    swr_free(&src->swr);
    av_channel_layout_uninit(&src->swr_in_layout);

    AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
    struct SwrContext *swr = NULL;
    if (swr_alloc_set_opts2(&swr,
                            &out_layout, AV_SAMPLE_FMT_S16, target_rate,
                            &in_layout, (enum AVSampleFormat)frame->format, frame->sample_rate,
                            0, NULL) < 0 || !swr) {
        av_channel_layout_uninit(&in_layout);
        return false;
    }
    if (swr_init(swr) < 0) {
        swr_free(&swr);
        av_channel_layout_uninit(&in_layout);
        return false;
    }
    src->swr = swr;
    src->swr_in_rate = frame->sample_rate;
    src->out_rate = target_rate;
    src->swr_in_fmt = (enum AVSampleFormat)frame->format;
    src->swr_in_layout = in_layout;
    return true;
}

static bool audio_open_stream(ApAudioSource *src, int stream_index)
{
    if (!src || !src->format || stream_index < 0 || (unsigned)stream_index >= src->format->nb_streams)
        return false;
    AVStream *st = src->format->streams[stream_index];
    if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) return false;
    const AVCodec *dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) {
        snprintf(src->error, sizeof(src->error), "No FFmpeg audio decoder for codec id %d", (int)st->codecpar->codec_id);
        return false;
    }
    AVCodecContext *ctx = avcodec_alloc_context3(dec);
    if (!ctx) return false;
    if (avcodec_parameters_to_context(ctx, st->codecpar) < 0 || avcodec_open2(ctx, dec, NULL) < 0) {
        avcodec_free_context(&ctx);
        snprintf(src->error, sizeof(src->error), "Failed to open FFmpeg audio decoder %s", dec->name);
        return false;
    }
    avcodec_free_context(&src->codec);
    swr_free(&src->swr);
    av_channel_layout_uninit(&src->swr_in_layout);
    src->codec = ctx;
    src->audio_stream = stream_index;
    src->out_rate = (ctx->sample_rate >= 8000 && ctx->sample_rate <= 48000) ? ctx->sample_rate : 48000;
    for (unsigned i = 0; i < src->format->nb_streams; i++) {
        src->format->streams[i]->discard = ((int)i == stream_index) ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }
    return true;
}

int32_t ap_audio_open(ApDvdRead read, ApDvdSeek seek, void *opaque, int32_t preferred_ordinal, ApAudioSource **output)
{
    if (!read || !seek || !output) return AP_HEVC_INVALID;
    *output = NULL;
    ApAudioSource *src = av_mallocz(sizeof(ApAudioSource));
    if (!src) return AP_HEVC_MEMORY;
    src->audio_stream = -1;
    src->origin_us = AV_NOPTS_VALUE;
    src->last_pts_us = 0;
    src->out_rate = 48000;

    if (!open_custom_avformat(read, seek, opaque, &src->format, &src->io, 0, src->error, sizeof(src->error))) {
        av_free(src);
        return AP_HEVC_FORMAT;
    }

    int target_stream = -1;
    int seen = 0;
    for (unsigned i = 0; i < src->format->nb_streams; i++) {
        AVStream *st = src->format->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            if (preferred_ordinal >= 0 && seen == preferred_ordinal) {
                target_stream = (int)i;
                break;
            }
            seen++;
        }
    }
    if (target_stream < 0) {
        target_stream = av_find_best_stream(src->format, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    }
    if (target_stream < 0) {
        ap_audio_close(src);
        return AP_HEVC_FORMAT;
    }

    /* 以容器起点或最早视频/音频流起点作为 0 基准，确保音轨 PTS 与系统 MediaPlayer 视频时钟一致。 */
    if (src->format->start_time != AV_NOPTS_VALUE) {
        src->origin_us = src->format->start_time;
    } else {
        int64_t earliest = AV_NOPTS_VALUE;
        for (unsigned i = 0; i < src->format->nb_streams; i++) {
            AVStream *st = src->format->streams[i];
            if ((st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO || st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) &&
                st->start_time != AV_NOPTS_VALUE) {
                int64_t us = av_rescale_q(st->start_time, st->time_base, AV_TIME_BASE_Q);
                if (earliest == AV_NOPTS_VALUE || us < earliest) earliest = us;
            }
        }
        src->origin_us = earliest;
    }

    src->packet = av_packet_alloc();
    src->frame = av_frame_alloc();
    if (!src->packet || !src->frame || !audio_open_stream(src, target_stream)) {
        ap_audio_close(src);
        return AP_HEVC_CODEC;
    }

    *output = src;
    return AP_HEVC_OK;
}

int32_t ap_audio_track_count(const ApAudioSource *source)
{
    if (!source || !source->format) return 0;
    int32_t count = 0;
    for (unsigned i = 0; i < source->format->nb_streams; i++) {
        if (source->format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) count++;
    }
    return count;
}

int32_t ap_audio_get_track(const ApAudioSource *source, int32_t ordinal, ApMediaAudioTrack *track)
{
    if (!source || !source->format || !track || ordinal < 0) return 0;
    memset(track, 0, sizeof(*track));
    int32_t seen = 0;
    for (unsigned i = 0; i < source->format->nb_streams; i++) {
        const AVStream *st = source->format->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        if (seen++ != ordinal) continue;
        track->stream_index = (int32_t)i;
        track->sample_rate = st->codecpar->sample_rate;
        track->channels = st->codecpar->ch_layout.nb_channels;
        track->is_default = (st->disposition & AV_DISPOSITION_DEFAULT) ? 1 : 0;
        const AVCodecDescriptor *desc = avcodec_descriptor_get(st->codecpar->codec_id);
        if (desc && desc->name) snprintf(track->codec_name, sizeof(track->codec_name), "%s", desc->name);
        const AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
        if (lang && lang->value) snprintf(track->language, sizeof(track->language), "%s", lang->value);
        const AVDictionaryEntry *title = av_dict_get(st->metadata, "title", NULL, 0);
        if (title && title->value) snprintf(track->title, sizeof(track->title), "%s", title->value);
        return 1;
    }
    return 0;
}

int32_t ap_audio_selected_stream(const ApAudioSource *source)
{
    return source ? source->audio_stream : -1;
}

int32_t ap_audio_select(ApAudioSource *source, int32_t stream_index)
{
    if (!source || !source->format) return AP_HEVC_INVALID;
    if (stream_index == source->audio_stream) return AP_HEVC_OK;
    return audio_open_stream(source, stream_index) ? AP_HEVC_OK : AP_HEVC_CODEC;
}

int32_t ap_audio_seek(ApAudioSource *source, int64_t target_us)
{
    if (!source || !source->format || target_us < 0) return AP_HEVC_INVALID;
    int64_t abs_us = (source->origin_us == AV_NOPTS_VALUE ? 0 : source->origin_us) + target_us;
    int res = avformat_seek_file(source->format, -1, INT64_MIN, abs_us, abs_us, 0);
    if (res < 0 && source->audio_stream >= 0) {
        AVStream *st = source->format->streams[source->audio_stream];
        int64_t ts = av_rescale_q(abs_us, AV_TIME_BASE_Q, st->time_base);
        res = av_seek_frame(source->format, source->audio_stream, ts, AVSEEK_FLAG_BACKWARD);
    }
    if (source->codec) avcodec_flush_buffers(source->codec);
    swr_free(&source->swr);
    av_channel_layout_uninit(&source->swr_in_layout);
    source->drained = false;
    source->last_pts_us = target_us;
    return res < 0 ? AP_HEVC_CODEC : AP_HEVC_OK;
}

static int32_t audio_drain_frames(ApAudioSource *src, ApDvdAudio sink, void *cb_opaque, bool *emitted)
{
    AVStream *st = src->format->streams[src->audio_stream];
    while (true) {
        int r = avcodec_receive_frame(src->codec, src->frame);
        if (r == AVERROR(EAGAIN)) return AP_HEVC_AGAIN;
        if (r == AVERROR_EOF) return AP_HEVC_EOS;
        if (r < 0) return AP_HEVC_CODEC;

        if (src->frame->nb_samples > 0 && audio_ensure_swr(src, src->frame)) {
            int64_t pts_us;
            int64_t raw_pts = src->frame->best_effort_timestamp;
            if (raw_pts != AV_NOPTS_VALUE) {
                int64_t abs_us = av_rescale_q(raw_pts, st->time_base, AV_TIME_BASE_Q);
                if (src->origin_us == AV_NOPTS_VALUE) src->origin_us = abs_us;
                pts_us = abs_us - src->origin_us;
                if (pts_us < 0) pts_us = 0;
            } else {
                pts_us = src->last_pts_us;
            }

            uint8_t *out_planes[1] = { (uint8_t *)src->scratch };
            int max_out = AP_MEDIA_MAX_AUDIO_FRAME_SAMPLES;
            int out_frames = swr_convert(src->swr, out_planes, max_out,
                                         (const uint8_t *const *)src->frame->extended_data,
                                         src->frame->nb_samples);
            if (out_frames > 0) {
                sink(cb_opaque, src->scratch, out_frames, src->out_rate, 2, pts_us);
                src->last_pts_us = pts_us + ((int64_t)out_frames * 1000000LL) / (src->out_rate > 0 ? src->out_rate : 48000);
                *emitted = true;
            }
        }
        av_frame_unref(src->frame);
    }
}

int32_t ap_audio_read_pcm(ApAudioSource *source, ApDvdAudio sink, void *cb_opaque)
{
    if (!source || !source->codec || !sink) return AP_HEVC_INVALID;
    bool emitted = false;
    int32_t st = audio_drain_frames(source, sink, cb_opaque, &emitted);
    if (emitted) return AP_HEVC_OK;
    if (st == AP_HEVC_EOS) return AP_HEVC_EOS;
    if (source->drained) return AP_HEVC_EOS;

    for (int iter = 0; iter < 512; iter++) {
        int r = av_read_frame(source->format, source->packet);
        if (r == AVERROR_EOF) {
            source->drained = true;
            avcodec_send_packet(source->codec, NULL);
            st = audio_drain_frames(source, sink, cb_opaque, &emitted);
            return emitted ? AP_HEVC_OK : AP_HEVC_EOS;
        }
        if (r < 0) return AP_HEVC_CODEC;
        if (source->packet->stream_index != source->audio_stream) {
            av_packet_unref(source->packet);
            continue;
        }
        int send = avcodec_send_packet(source->codec, source->packet);
        av_packet_unref(source->packet);
        if (send < 0 && send != AVERROR(EAGAIN)) continue;
        st = audio_drain_frames(source, sink, cb_opaque, &emitted);
        if (emitted) return AP_HEVC_OK;
        if (st == AP_HEVC_EOS) return AP_HEVC_EOS;
    }
    return AP_HEVC_AGAIN;
}

const char *ap_audio_last_error(const ApAudioSource *source)
{
    return (source && source->error[0]) ? source->error : "Audio decode failed";
}

void ap_audio_close(ApAudioSource *source)
{
    if (!source) return;
    av_packet_free(&source->packet);
    av_frame_free(&source->frame);
    avcodec_free_context(&source->codec);
    swr_free(&source->swr);
    av_channel_layout_uninit(&source->swr_in_layout);
    avformat_close_input(&source->format);
    if (source->io) {
        av_freep(&source->io->buffer);
        avio_context_free(&source->io);
    }
    av_free(source);
}
