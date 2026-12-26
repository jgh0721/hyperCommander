#pragma once
#include "mediaConversion.hpp"
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavcodec/codec_desc.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace hc::media
{
inline QString AvError(int Code)
{
    char Message[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(Code, Message, sizeof(Message));
    return QString::fromUtf8(Message);
}
struct InputFile
{
    AVFormatContext *context_ = nullptr;
    ~InputFile()
    {
        // 열기 전에 취소된 경우 지연 로드 DLL을 호출하지 않는다.
        if (context_) avformat_close_input(&context_);
    }
    int OpenHeader(const QString &Path)
    {
        AVDictionary *Options = nullptr;
        av_dict_set(&Options, "protocol_whitelist", "file", 0);
        int Result = avformat_open_input(&context_, Path.toUtf8().constData(), nullptr, &Options);
        av_dict_free(&Options);
        return Result;
    }
    int Open(const QString &Path)
    {
        const int Result = OpenHeader(Path);
        return Result < 0 ? Result : avformat_find_stream_info(context_, nullptr);
    }
};
} // namespace hc::media
