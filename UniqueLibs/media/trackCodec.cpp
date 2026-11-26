#include "stdafx.h"
#include "trackCodec.hpp"

namespace hc::media
{
TrackCodec::~TrackCodec()
{
    av_frame_free(&decoded_);
    av_packet_free(&encoded_);
    avcodec_free_context(&decoder_);
    avcodec_free_context(&encoder_);
    swr_free(&resampler_);
    sws_freeContext(scaler_);
    if (fifo_)
        av_audio_fifo_free(fifo_);
}

int TrackCodec::Open(const Output &Plan, const Stream &Track, AVStream *Input, AVFormatContext *Container)
{
    preserveStart_ = Plan.kind_ == Kind::Video;
    input_ = Input;
    mux_ = Container;
    const auto AddStream = [&]() {
        output_ = avformat_new_stream(Container, nullptr);
        if (!output_)
            return false;
        av_dict_copy(&output_->metadata, Input->metadata, 0);
        av_dict_set(&output_->metadata, "language", Track.language_.toUtf8(), 0);
        output_->disposition = (Input->disposition & ~AV_DISPOSITION_DEFAULT) | (Track.default_ ? AV_DISPOSITION_DEFAULT : 0);
        return true;
    };
    const auto *Parameters = Input->codecpar;
    if (Track.method_ == Method::Copy)
    {
        if (!AddStream())
            return AVERROR(ENOMEM);
        output_->time_base = Input->time_base;
        const int Result = avcodec_parameters_copy(output_->codecpar, Parameters);
        output_->codecpar->codec_tag = 0;
        return Result;
    }
    const auto *Reader = avcodec_find_decoder(Parameters->codec_id);
    const auto *Writer = avcodec_find_encoder_by_name(Track.encoder_.toLatin1());
    if (!Reader || !Writer || Writer->type != Parameters->codec_type)
        return AVERROR_ENCODER_NOT_FOUND;
    decoder_ = avcodec_alloc_context3(Reader);
    encoder_ = avcodec_alloc_context3(Writer);
    decoded_ = av_frame_alloc();
    encoded_ = av_packet_alloc();
    if (!decoder_ || !encoder_ || !decoded_ || !encoded_)
        return AVERROR(ENOMEM);
    int Result = avcodec_parameters_to_context(decoder_, Parameters);
    if (Result < 0)
        return Result;
    decoder_->pkt_timebase = Input->time_base;
    if ((Result = avcodec_open2(decoder_, Reader, nullptr)) < 0)
        return Result;
    if (Container->oformat->flags & AVFMT_GLOBALHEADER)
        encoder_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    const void *Formats = nullptr;
    if (Writer->type == AVMEDIA_TYPE_AUDIO)
    {
        if (decoder_->sample_rate <= 0 || decoder_->ch_layout.nb_channels <= 0)
            return AVERROR_INVALIDDATA;
        if (decoder_->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        {
            const int Channels = decoder_->ch_layout.nb_channels;
            av_channel_layout_uninit(&decoder_->ch_layout);
            av_channel_layout_default(&decoder_->ch_layout, Channels);
        }
        encoder_->sample_rate = Plan.sampleRate_ ? Plan.sampleRate_ : decoder_->sample_rate;
        const void *Rates = nullptr;
        avcodec_get_supported_config(encoder_, Writer, AV_CODEC_CONFIG_SAMPLE_RATE, 0, &Rates, nullptr);
        if (Rates && !Plan.sampleRate_)
        {
            const int *Values = static_cast<const int *>(Rates);
            for (int I = 0; Values[I]; ++I)
                if (I == 0 ||
                    std::abs(Values[I] - decoder_->sample_rate) < std::abs(encoder_->sample_rate - decoder_->sample_rate))
                    encoder_->sample_rate = Values[I];
        }
        encoder_->time_base = {1, encoder_->sample_rate};
        if (Plan.channels_)
            av_channel_layout_default(&encoder_->ch_layout, Plan.channels_);
        else if ((Result = av_channel_layout_copy(&encoder_->ch_layout, &decoder_->ch_layout)) < 0)
            return Result;
        avcodec_get_supported_config(encoder_, Writer, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &Formats, nullptr);
        encoder_->sample_fmt = decoder_->sample_fmt;
        if (Formats)
        {
            const auto *Values = static_cast<const AVSampleFormat *>(Formats);
            encoder_->sample_fmt = Values[0];
            for (int I = 0; Values[I] != AV_SAMPLE_FMT_NONE; ++I)
                if (av_get_packed_sample_fmt(Values[I]) == av_get_packed_sample_fmt(decoder_->sample_fmt))
                {
                    encoder_->sample_fmt = Values[I];
                    break;
                }
        }
        if (Writer->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME || Writer->id == AV_CODEC_ID_FLAC)
            encoder_->bits_per_raw_sample = decoder_->bits_per_raw_sample;
        if (Plan.bitRate_)
            encoder_->bit_rate = Plan.bitRate_;
        beginSample_ = av_rescale(Plan.beginCd_, decoder_->sample_rate, 75);
        if (Plan.endCd_ >= 0)
            endSample_ = av_rescale(Plan.endCd_, decoder_->sample_rate, 75);
    }
    else if (Writer->type == AVMEDIA_TYPE_VIDEO)
    {
        encoder_->width = decoder_->width;
        encoder_->height = decoder_->height;
        encoder_->sample_aspect_ratio = decoder_->sample_aspect_ratio;
        const auto Rate = Input->avg_frame_rate.num > 0 ? Input->avg_frame_rate : AVRational{25, 1};
        encoder_->framerate = Rate;
        encoder_->time_base = av_inv_q(Rate);
        avcodec_get_supported_config(encoder_, Writer, AV_CODEC_CONFIG_PIX_FORMAT, 0, &Formats, nullptr);
        encoder_->pix_fmt = decoder_->pix_fmt;
        if (Formats)
        {
            const auto *Values = static_cast<const AVPixelFormat *>(Formats);
            encoder_->pix_fmt = Values[0];
            for (int I = 0; Values[I] != AV_PIX_FMT_NONE; ++I)
                if (Values[I] == decoder_->pix_fmt)
                {
                    encoder_->pix_fmt = Values[I];
                    break;
                }
        }
        encoder_->bit_rate = 4000000;
    }
    else if (Writer->type == AVMEDIA_TYPE_SUBTITLE)
    {
        const auto *Description = avcodec_descriptor_get(Parameters->codec_id);
        if (!Description || !(Description->props & AV_CODEC_PROP_TEXT_SUB))
            return AVERROR(ENOSYS);
        encoder_->time_base = {1, 1000};
        if (decoder_->subtitle_header_size)
        {
            encoder_->subtitle_header =
                static_cast<uint8_t *>(av_mallocz(decoder_->subtitle_header_size + AV_INPUT_BUFFER_PADDING_SIZE));
            if (!encoder_->subtitle_header)
                return AVERROR(ENOMEM);
            memcpy(encoder_->subtitle_header, decoder_->subtitle_header, decoder_->subtitle_header_size);
            encoder_->subtitle_header_size = decoder_->subtitle_header_size;
        }
    }
    else
        return AVERROR(ENOSYS);
    if (Writer->capabilities & AV_CODEC_CAP_EXPERIMENTAL)
        encoder_->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    if ((Result = avcodec_open2(encoder_, Writer, nullptr)) < 0)
        return Result;

    if (Writer->type == AVMEDIA_TYPE_AUDIO)
    {
        Result = swr_alloc_set_opts2(&resampler_, &encoder_->ch_layout, encoder_->sample_fmt, encoder_->sample_rate,
                                     &decoder_->ch_layout, decoder_->sample_fmt, decoder_->sample_rate, 0, nullptr);
        if (Result < 0 || (Result = swr_init(resampler_)) < 0)
            return Result;
        fifo_ = av_audio_fifo_alloc(encoder_->sample_fmt, encoder_->ch_layout.nb_channels, 1);
        if (!fifo_)
            return AVERROR(ENOMEM);
    }
    if (!AddStream())
        return AVERROR(ENOMEM);
    output_->time_base = encoder_->time_base;
    return avcodec_parameters_from_context(output_->codecpar, encoder_);
}

int TrackCodec::encode(AVFrame *Frame)
{
    int Result = avcodec_send_frame(encoder_, Frame);
    if (Result < 0)
        return Result;
    while ((Result = avcodec_receive_packet(encoder_, encoded_)) >= 0)
    {
        av_packet_rescale_ts(encoded_, encoder_->time_base, output_->time_base);
        encoded_->stream_index = output_->index;
        if ((Result = av_interleaved_write_frame(mux_, encoded_)) < 0)
            return Result;
    }
    return Result == AVERROR(EAGAIN) || Result == AVERROR_EOF ? 0 : Result;
}

int TrackCodec::drainSamples(bool Final)
{
    const int Block = encoder_->frame_size ? encoder_->frame_size : 4096;
    int Result = 0;
    while (av_audio_fifo_size(fifo_) >= Block || (Final && av_audio_fifo_size(fifo_)))
    {
        AVFrame *Frame = av_frame_alloc();
        if (!Frame)
            return AVERROR(ENOMEM);
        Frame->format = encoder_->sample_fmt;
        Frame->sample_rate = encoder_->sample_rate;
        Frame->nb_samples = std::min(Block, av_audio_fifo_size(fifo_));
        Frame->pts = audioStart_ + samplesWritten_;
        samplesWritten_ += Frame->nb_samples;
        Result = av_channel_layout_copy(&Frame->ch_layout, &encoder_->ch_layout);
        if (Result >= 0)
            Result = av_frame_get_buffer(Frame, 0);
        if (Result >= 0)
            Result = av_audio_fifo_read(fifo_, reinterpret_cast<void **>(Frame->extended_data), Frame->nb_samples);
        if (Result >= 0)
            Result = encode(Frame);
        av_frame_free(&Frame);
        if (Result < 0)
            break;
    }
    return Result;
}

int TrackCodec::convertSamples(const uint8_t **Data, int Count)
{
    const int Capacity = swr_get_out_samples(resampler_, Count);
    if (Capacity <= 0)
        return Capacity;
    uint8_t **Buffer = nullptr;
    int Stride = 0;
    int Result = av_samples_alloc_array_and_samples(&Buffer, &Stride, encoder_->ch_layout.nb_channels, Capacity,
                                                    encoder_->sample_fmt, 0);
    if (Result >= 0)
        Result = swr_convert(resampler_, Buffer, Capacity, Data, Count);
    if (Result > 0)
        Result = av_audio_fifo_write(fifo_, reinterpret_cast<void **>(Buffer), Result);
    if (Buffer)
        av_freep(&Buffer[0]);
    av_freep(&Buffer);
    if (Result < 0)
        return Result;
    return drainSamples(false);
}

int TrackCodec::process(AVFrame *Frame)
{
    if (resampler_)
    {
        const auto Start = samplesRead_;
        if (!Start && preserveStart_ && Frame->best_effort_timestamp != AV_NOPTS_VALUE)
            audioStart_ = av_rescale_q(Frame->best_effort_timestamp, input_->time_base, encoder_->time_base);
        samplesRead_ += Frame->nb_samples;
        const auto First = std::max(Start, beginSample_);
        const auto Last = endSample_ < 0 ? samplesRead_ : std::min(samplesRead_, endSample_);
        if (First >= Last)
            return 0;
        position_ = av_rescale(Last - beginSample_, AV_TIME_BASE, decoder_->sample_rate);
        const bool Planar = av_sample_fmt_is_planar(decoder_->sample_fmt);
        const auto Channels = decoder_->ch_layout.nb_channels;
        std::vector<const uint8_t *> Data(Planar ? Channels : 1);
        const auto Offset = (First - Start) * av_get_bytes_per_sample(decoder_->sample_fmt) * (Planar ? 1 : Channels);
        for (size_t I = 0; I < Data.size(); ++I)
            Data[I] = Frame->extended_data[I] + Offset;
        return convertSamples(Data.data(), int(Last - First));
    }
    const auto Pts = Frame->best_effort_timestamp;
    Frame->pts = Pts == AV_NOPTS_VALUE ? samplesWritten_ : av_rescale_q(Pts, input_->time_base, encoder_->time_base);
    samplesWritten_ = Frame->pts + 1;
    position_ = av_rescale_q(Frame->pts, encoder_->time_base, {1, AV_TIME_BASE});
    if (Frame->format == encoder_->pix_fmt)
        return encode(Frame);
    AVFrame *Target = av_frame_alloc();
    if (!Target)
        return AVERROR(ENOMEM);
    Target->format = encoder_->pix_fmt;
    Target->width = encoder_->width;
    Target->height = encoder_->height;
    Target->pts = Frame->pts;
    int Result = av_frame_get_buffer(Target, 0);
    if (Result >= 0)
    {
        scaler_ =
            sws_getCachedContext(scaler_, Frame->width, Frame->height, static_cast<AVPixelFormat>(Frame->format), Target->width,
                                 Target->height, encoder_->pix_fmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
        Result = scaler_ ? sws_scale(scaler_, Frame->data, Frame->linesize, 0, Frame->height, Target->data, Target->linesize)
                         : AVERROR(ENOMEM);
    }
    if (Result >= 0)
        Result = encode(Target);
    av_frame_free(&Target);
    return Result;
}

int TrackCodec::Write(AVPacket *Packet)
{
    if (!encoder_)
    {
        if (!Packet)
            return 0;
        if (Packet->pts != AV_NOPTS_VALUE)
            position_ = av_rescale_q(Packet->pts, input_->time_base, {1, AV_TIME_BASE});
        av_packet_rescale_ts(Packet, input_->time_base, output_->time_base);
        Packet->stream_index = output_->index;
        Packet->pos = -1;
        return av_interleaved_write_frame(mux_, Packet);
    }
    if (encoder_->codec_type == AVMEDIA_TYPE_SUBTITLE)
    {
        if (!Packet)
            return 0;
        AVSubtitle Subtitle{};
        int Got = 0;
        int Result = avcodec_decode_subtitle2(decoder_, &Subtitle, &Got, Packet);
        const auto Release = qScopeGuard([&] { avsubtitle_free(&Subtitle); });
        if (Result < 0 || !Got)
            return std::min(Result, 0);
        const int Capacity = std::max(Packet->size, 65536);
        if (Capacity > INT_MAX / 2)
            return AVERROR(ENOMEM);
        if ((Result = av_new_packet(encoded_, Capacity * 2)) < 0)
            return Result;
        Result = avcodec_encode_subtitle(encoder_, encoded_->data, encoded_->size, &Subtitle);
        if (Result < 0)
            return Result;
        av_shrink_packet(encoded_, Result);
        encoded_->pts = Packet->pts;
        encoded_->dts = Packet->dts;
        encoded_->duration = Packet->duration;
        av_packet_rescale_ts(encoded_, input_->time_base, output_->time_base);
        encoded_->stream_index = output_->index;
        encoded_->flags |= AV_PKT_FLAG_KEY;
        if (Packet->pts != AV_NOPTS_VALUE)
            position_ = av_rescale_q(Packet->pts, input_->time_base, {1, AV_TIME_BASE});
        return av_interleaved_write_frame(mux_, encoded_);
    }
    int Result = avcodec_send_packet(decoder_, Packet);
    if (Result < 0)
        return Result;
    while ((Result = avcodec_receive_frame(decoder_, decoded_)) >= 0)
    {
        Result = process(decoded_);
        av_frame_unref(decoded_);
        if (Result < 0)
            return Result;
    }
    if (Result != AVERROR(EAGAIN) && Result != AVERROR_EOF)
        return Result;
    if (Packet)
        return 0;
    if (resampler_)
    {
        if ((Result = convertSamples(nullptr, 0)) < 0 || (Result = drainSamples(true)) < 0)
            return Result;
        if (samplesWritten_ == 0 || (endSample_ >= 0 && samplesRead_ < endSample_))
            return AVERROR_INVALIDDATA;
    }
    return encode(nullptr);
}
} // namespace hc::media
