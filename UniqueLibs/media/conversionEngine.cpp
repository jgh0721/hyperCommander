#include "stdafx.h"
#include "conversionEngine.hpp"

/// 모듈
#include "trackCodec.hpp"
#include <map>

namespace hc::media
{
namespace
{
class ImageConversion final : public Conversion
{
  public:
    ImageConversion(const Output &Plan, const QString &Target) : plan_(Plan), target_(Target)
    {
    }
    bool Advance(bool &Finished, qint64 &Position, QString &Error) override
    {
        QImageReader Reader(plan_.source_);
        Reader.setAutoTransform(true);
        auto Image = Reader.read();
        if (Image.isNull())
        {
            Error = Reader.errorString();
            return false;
        }
        QImageWriter Writer(target_, plan_.format_.toLatin1());
        if (Writer.supportsOption(QImageIOHandler::Quality))
            Writer.setQuality(plan_.lossless_ ? 100 : plan_.imageQuality_);
        if (!Writer.write(Image))
        {
            Error = Writer.errorString();
            return false;
        }
        Finished = true;
        Position = 1;
        return true;
    }
    QString Details() const override
    {
        return plan_.format_;
    }

  private:
    Output plan_;
    QString target_;
};

struct Source
{
    InputFile file_;
    AVPacket *packet_ = av_packet_alloc();
    std::map<int, std::unique_ptr<TrackCodec>> tracks_;
    bool ready_ = false, eof_ = false;
    ~Source()
    {
        av_packet_free(&packet_);
    }
    qint64 Time() const
    {
        const auto Timestamp = packet_->dts == AV_NOPTS_VALUE ? packet_->pts : packet_->dts;
        return Timestamp == AV_NOPTS_VALUE
                   ? 0
                   : av_rescale_q(Timestamp, file_.context_->streams[packet_->stream_index]->time_base, {1, AV_TIME_BASE});
    }
};
class MediaConversion final : public Conversion
{
  public:
    ~MediaConversion() override
    {
        sources_.clear();
        if (mux_)
        {
            if (mux_->pb)
                avio_closep(&mux_->pb);
            avformat_free_context(mux_);
        }
    }
    bool Open(const Output &Plan, const QString &Path, QString &Error)
    {
        int Code = avformat_alloc_output_context2(&mux_, nullptr, Plan.format_.toLatin1(), Path.toUtf8());
        if (Code < 0)
        {
            Error = AvError(Code);
            return false;
        }
        for (const auto &Track : Plan.streams_)
        {
            if (Track.method_ == Method::Exclude)
                continue;
            auto &S = sources_[Track.path_];
            if (!S)
            {
                S = std::make_unique<Source>();
                if (!S->packet_ || (Code = S->file_.Open(Track.path_)) < 0)
                {
                    Error = Track.path_ + " · " + AvError(S->packet_ ? Code : AVERROR(ENOMEM));
                    return false;
                }
            }
            if (Track.index_ < 0 || unsigned(Track.index_) >= S->file_.context_->nb_streams ||
                S->tracks_.contains(Track.index_))
            {
                Error = QObject::tr("스트림 번호가 올바르지 않습니다.");
                return false;
            }
            QStringList Candidates{Track.encoder_};
            if (Track.method_ == Method::Encode && Track.encoder_.startsWith("auto:"))
            {
                Candidates.clear();
                for (const auto &E : Encoders(Track.encoder_.mid(5)))
                    Candidates << E.name_;
            }
            QStringList Failures;
            Code = AVERROR_ENCODER_NOT_FOUND;
            for (const auto &Candidate : Candidates)
            {
                const auto Streams = mux_->nb_streams;
                auto Choice = Track;
                Choice.encoder_ = Candidate;
                auto Pipeline = std::make_unique<TrackCodec>();
                Code = Pipeline->Open(Plan, Choice, S->file_.context_->streams[Track.index_], mux_);
                if (Code >= 0)
                {
                    if (!Candidate.isEmpty())
                        details_ += QString(" #%1 %2").arg(Track.index_).arg(Candidate);
                    S->tracks_[Track.index_] = std::move(Pipeline);
                    break;
                }
                Failures << Candidate + " · " + AvError(Code);
                if (mux_->nb_streams != Streams)
                    break;
            }
            if (Code < 0)
            {
                Error = Track.path_ + " · " + Failures.join(", ") + " · " + AvError(Code);
                return false;
            }
        }
        if (!mux_->nb_streams)
        {
            Error = QObject::tr("출력할 스트림이 없습니다.");
            return false;
        }
        for (auto It = Plan.tags_.cbegin(); It != Plan.tags_.cend(); ++It)
            av_dict_set(&mux_->metadata, It.key().toUtf8(), It.value().toUtf8(), 0);
        if ((Code = avio_open(&mux_->pb, Path.toUtf8(), AVIO_FLAG_WRITE)) < 0 ||
            (Code = avformat_write_header(mux_, nullptr)) < 0)
        {
            Error = Plan.format_ + " · " + AvError(Code);
            return false;
        }
        details_.prepend(Plan.format_);
        return true;
    }
    bool Advance(bool &Finished, qint64 &Position, QString &Error) override
    {
        int Code = 0;
        Finished = false;
        // Bound each slice, including discarded packets from unselected streams.
        for (int Budget = 0; Budget < 32; ++Budget)
        {
            Source *Next = nullptr;
            for (auto &[Name, Handle] : sources_)
            {
                auto &S = *Handle;
                if (S.eof_)
                    continue;
                if (!S.ready_)
                {
                    Code = av_read_frame(S.file_.context_, S.packet_);
                    if (Code == AVERROR_EOF)
                    {
                        S.eof_ = true;
                        continue;
                    }
                    if (Code < 0)
                    {
                        Error = Name + " · " + AvError(Code);
                        return false;
                    }
                    S.ready_ = true;
                }
                if (!Next || S.Time() < Next->Time())
                    Next = &S;
            }
            if (!Next)
            {
                for (auto &[Name, S] : sources_)
                    for (auto &[Index, T] : S->tracks_)
                        if ((Code = T->Write(nullptr)) < 0)
                        {
                            Error = Name + " · " + AvError(Code);
                            return false;
                        }
                Code = av_write_trailer(mux_);
                const int Close = avio_closep(&mux_->pb);
                if (Code < 0 || Close < 0)
                {
                    Error = AvError(Code < 0 ? Code : Close);
                    return false;
                }
                Finished = true;
                break;
            }
            auto It = Next->tracks_.find(Next->packet_->stream_index);
            if (It != Next->tracks_.end())
            {
                auto &T = *It->second;
                Code = T.Write(Next->packet_);
                if (Code < 0)
                {
                    Error = AvError(Code);
                    return false;
                }
                position_ = std::max(position_, T.Position());
                if (Next->tracks_.size() == 1 && T.EndOfRange())
                    Next->eof_ = true;
            }
            av_packet_unref(Next->packet_);
            Next->ready_ = false;
        }
        Position = position_;
        return true;
    }
    QString Details() const override
    {
        return details_;
    }

  private:
    std::map<QString, std::unique_ptr<Source>> sources_;
    AVFormatContext *mux_ = nullptr;
    qint64 position_ = 0;
    QString details_;
};
} // namespace

std::unique_ptr<Conversion> OpenConversion(const Output &Plan, const QString &Path, QString &Error)
{
    if (Plan.kind_ == Kind::Image)
        return std::make_unique<ImageConversion>(Plan, Path);
    if (!LoadRuntime(Error))
        return {};
    auto Engine = std::make_unique<MediaConversion>();
    if (!Engine->Open(Plan, Path, Error))
        return {};
    return Engine;
}
} // namespace hc::media
