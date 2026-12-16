#include "replay-trim.hpp"

#include <util/platform.h>

#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

#ifdef _WIN32
#include <cwchar>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

bool replay_ffmpeg_available()
{
#ifdef _WIN32
	/* The FFmpeg DLLs are delay-loaded (see CMakeLists.txt) so that the
	 * plugin still loads if OBS ships a different FFmpeg version. Check that
	 * the exact versions we were built against exist before calling them. */
	static const bool available = []() {
		const int majors[] = {LIBAVFORMAT_VERSION_MAJOR, LIBAVCODEC_VERSION_MAJOR, LIBAVUTIL_VERSION_MAJOR};
		const wchar_t *names[] = {L"avformat", L"avcodec", L"avutil"};
		for (int i = 0; i < 3; i++) {
			wchar_t dll[64];
			swprintf(dll, 64, L"%ls-%d.dll", names[i], majors[i]);
			if (!LoadLibraryW(dll))
				return false;
		}
		return true;
	}();
	return available;
#else
	return true;
#endif
}

namespace {
std::string av_error(int code)
{
	char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
	av_strerror(code, buf, sizeof(buf));
	return buf;
}

struct InputCloser {
	AVFormatContext *ctx = nullptr;
	~InputCloser()
	{
		if (ctx)
			avformat_close_input(&ctx);
	}
};

struct OutputCloser {
	AVFormatContext *ctx = nullptr;
	~OutputCloser()
	{
		if (!ctx)
			return;
		if (ctx->pb && !(ctx->oformat->flags & AVFMT_NOFILE))
			avio_closep(&ctx->pb);
		avformat_free_context(ctx);
	}
};

struct PacketFree {
	AVPacket *pkt = av_packet_alloc();
	~PacketFree() { av_packet_free(&pkt); }
};
} // namespace

double replay_probe_duration(const std::string &path)
{
	if (!replay_ffmpeg_available())
		return -1.0;

	InputCloser in;
	if (avformat_open_input(&in.ctx, path.c_str(), nullptr, nullptr) < 0)
		return -1.0;
	if (avformat_find_stream_info(in.ctx, nullptr) < 0)
		return -1.0;
	if (in.ctx->duration <= 0)
		return -1.0;
	return (double)in.ctx->duration / AV_TIME_BASE;
}

static bool trim(const std::string &in_path, const std::string &out_path, double keep_seconds, std::string &error)
{
	InputCloser in;
	int ret = avformat_open_input(&in.ctx, in_path.c_str(), nullptr, nullptr);
	if (ret < 0) {
		error = "open input: " + av_error(ret);
		return false;
	}
	ret = avformat_find_stream_info(in.ctx, nullptr);
	if (ret < 0) {
		error = "read stream info: " + av_error(ret);
		return false;
	}

	int video = av_find_best_stream(in.ctx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
	if (video < 0) {
		error = "no video stream";
		return false;
	}

	OutputCloser out;
	ret = avformat_alloc_output_context2(&out.ctx, nullptr, nullptr, out_path.c_str());
	if (ret < 0 || !out.ctx) {
		error = "create output: " + av_error(ret);
		return false;
	}

	/* Copy every audio and video stream as-is. */
	std::vector<int> map(in.ctx->nb_streams, -1);
	for (unsigned i = 0; i < in.ctx->nb_streams; i++) {
		AVStream *ist = in.ctx->streams[i];
		AVMediaType type = ist->codecpar->codec_type;
		if (type != AVMEDIA_TYPE_VIDEO && type != AVMEDIA_TYPE_AUDIO)
			continue;

		AVStream *ost = avformat_new_stream(out.ctx, nullptr);
		if (!ost) {
			error = "create output stream";
			return false;
		}
		ret = avcodec_parameters_copy(ost->codecpar, ist->codecpar);
		if (ret < 0) {
			error = "copy codec parameters: " + av_error(ret);
			return false;
		}
		ost->codecpar->codec_tag = 0;
		ost->time_base = ist->time_base;
		av_dict_copy(&ost->metadata, ist->metadata, 0);
		map[i] = ost->index;
	}

	if (!(out.ctx->oformat->flags & AVFMT_NOFILE)) {
		ret = avio_open(&out.ctx->pb, out_path.c_str(), AVIO_FLAG_WRITE);
		if (ret < 0) {
			error = "open output file: " + av_error(ret);
			return false;
		}
	}
	ret = avformat_write_header(out.ctx, nullptr);
	if (ret < 0) {
		error = "write header: " + av_error(ret);
		return false;
	}

	/* Seek to the last video keyframe at or before the cut point. */
	int64_t start = in.ctx->start_time != AV_NOPTS_VALUE ? in.ctx->start_time : 0;
	int64_t cut = start + in.ctx->duration - (int64_t)(keep_seconds * AV_TIME_BASE);
	if (cut > start) {
		AVStream *vst = in.ctx->streams[video];
		int64_t vcut = av_rescale_q(cut, AV_TIME_BASE_Q, vst->time_base);
		if (av_seek_frame(in.ctx, video, vcut, AVSEEK_FLAG_BACKWARD) < 0)
			av_seek_frame(in.ctx, -1, cut, AVSEEK_FLAG_BACKWARD);
	}

	/* All streams are shifted by the same amount (the first kept video
	 * keyframe's dts), which keeps audio and video in sync. */
	PacketFree p;
	AVPacket *pkt = p.pkt;
	bool have_base = false;
	int64_t base_us = 0;

	while ((ret = av_read_frame(in.ctx, pkt)) >= 0) {
		int idx = pkt->stream_index;
		if (idx < 0 || (unsigned)idx >= map.size() || map[idx] < 0) {
			av_packet_unref(pkt);
			continue;
		}
		AVStream *ist = in.ctx->streams[idx];
		int64_t ts = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;

		if (!have_base) {
			if (idx != video || !(pkt->flags & AV_PKT_FLAG_KEY) || ts == AV_NOPTS_VALUE) {
				av_packet_unref(pkt);
				continue;
			}
			base_us = av_rescale_q(ts, ist->time_base, AV_TIME_BASE_Q);
			have_base = true;
		}

		int64_t offset = av_rescale_q(base_us, AV_TIME_BASE_Q, ist->time_base);
		if (pkt->pts != AV_NOPTS_VALUE)
			pkt->pts -= offset;
		if (pkt->dts != AV_NOPTS_VALUE)
			pkt->dts -= offset;

		/* Audio from before the first kept keyframe is dropped. */
		if (idx != video && pkt->pts != AV_NOPTS_VALUE && pkt->pts < 0) {
			av_packet_unref(pkt);
			continue;
		}

		AVStream *ost = out.ctx->streams[map[idx]];
		av_packet_rescale_ts(pkt, ist->time_base, ost->time_base);
		pkt->stream_index = map[idx];
		pkt->pos = -1;

		ret = av_interleaved_write_frame(out.ctx, pkt);
		if (ret < 0) {
			error = "write packet: " + av_error(ret);
			return false;
		}
	}

	if (ret != AVERROR_EOF) {
		error = "read packet: " + av_error(ret);
		return false;
	}
	if (!have_base) {
		error = "no video keyframe found";
		return false;
	}

	ret = av_write_trailer(out.ctx);
	if (ret < 0) {
		error = "write trailer: " + av_error(ret);
		return false;
	}
	return true;
}

bool replay_trim_tail(const std::string &in, const std::string &out, double keep_seconds, std::string &error)
{
	if (!replay_ffmpeg_available()) {
		error = "FFmpeg " LIBAVFORMAT_IDENT " libraries not found in this OBS install";
		return false;
	}
	bool ok = trim(in, out, keep_seconds, error);
	if (!ok)
		os_unlink(out.c_str());
	return ok;
}
