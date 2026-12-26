#include "stdafx.h"
#include "loudnessMeter.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/media/avSupport.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <ebur128.h>
#include <libavutil/replaygain.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFile>
#include <memory>
#include <vector>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::audio
{
    namespace
    {
        int interrupt( void* Token )
        {
            return static_cast<const std::stop_token*>( Token )->stop_requested();
        }

        // AVFormatContext를 먼저 닫은 후 사용자 버퍼와 파일을 해제한다.
        struct NetworkInput
        {
            QFile file_;
            AVIOContext* io_ = nullptr;
            const MeasureOptions& options_;
            std::stop_token stop_;
            bool afterSeek_ = false;

            NetworkInput( const MeasureOptions& Options, std::stop_token Stop ) : options_( Options ), stop_( Stop ) {}
            ~NetworkInput()
            {
                if( !io_ ) return;
                av_freep( &io_->buffer );
                avio_context_free( &io_ );
            }

            static int Read( void* Opaque, uint8_t* Buffer, int Size )
            {
                auto& Input = *static_cast<NetworkInput*>( Opaque );
                if( Input.stop_.stop_requested() ) return AVERROR_EXIT;
                // 탐색 후 첫 읽기도 기본은 256 KiB다. 비교 시험에서만 크기를 달리한다.
                if( std::exchange( Input.afterSeek_, false ) ) Size = std::min( Size, Input.options_.seekSize_ );
                const auto Count = Input.file_.read( reinterpret_cast<char*>( Buffer ), Size );
                if( Count > 0 && Input.options_.read_ ) Input.options_.read_( int( Count ) );
                if( Input.stop_.stop_requested() ) return AVERROR_EXIT;
                return Count > 0 ? int( Count ) : Count == 0 ? AVERROR_EOF : AVERROR( EIO );
            }

            static int64_t Seek( void* Opaque, int64_t Offset, int Whence )
            {
                auto& Input = *static_cast<NetworkInput*>( Opaque );
                if( Input.stop_.stop_requested() ) return AVERROR_EXIT;
                Whence &= ~AVSEEK_FORCE;
                if( Whence == AVSEEK_SIZE ) return Input.file_.size();
                if( Whence == SEEK_CUR ) Offset = av_sat_add64( Input.file_.pos(), Offset );
                else if( Whence == SEEK_END ) Offset = av_sat_add64( Input.file_.size(), Offset );
                else if( Whence != SEEK_SET ) return AVERROR( EINVAL );
                if( Offset < 0 || !Input.file_.seek( Offset ) ) return AVERROR( EIO );
                Input.afterSeek_ = true;
                return Offset;
            }

            bool Attach( const QString& Path, AVFormatContext& Context )
            {
                file_.setFileName( Path );
                if( !file_.open( QIODevice::ReadOnly | QIODevice::Unbuffered ) ) return false;
                if( options_.opened_ ) options_.opened_();
                if( stop_.stop_requested() ) return false;
                auto* Data = static_cast<uint8_t*>( av_malloc( options_.bufferSize_ ) );
                if( !Data ) return false;
                io_ = avio_alloc_context( Data, options_.bufferSize_, 0, this, Read, nullptr, Seek );
                if( !io_ ) { av_free( Data ); return false; }
                Context.pb = io_;
                Context.flags |= AVFMT_FLAG_CUSTOM_IO;
                // 재생 목록 등에서 별도 파일이나 URL을 열지 않는다.
                Context.io_open = []( AVFormatContext*, AVIOContext**, const char*, int, AVDictionary** ) { return AVERROR( EACCES ); };
                return true;
            }
        };

        int openAudio( media::InputFile& File, const QString& Path, std::stop_token& Stop, const AVCodec** Decoder, NetworkInput* Network = nullptr )
        {
            QString Error;
            if( Stop.stop_requested() || !media::LoadRuntime( Error ) ) return -1;
            File.context_ = avformat_alloc_context();
            if( !File.context_ ) return -1;
            File.context_->interrupt_callback = { interrupt, &Stop };
            if( Network && !Network->Attach( Path, *File.context_ ) ) return -1;
            if( Decoder )
            {
                if( File.Open( Path ) < 0 || Stop.stop_requested() ) return -1;
                return av_find_best_stream( File.context_, AVMEDIA_TYPE_AUDIO, -1, -1, Decoder, 0 );
            }
            // 태그만 읽을 때는 스트림 정보 조사를 위한 본문 디코딩을 피한다.
            if( File.OpenHeader( Path ) < 0 || Stop.stop_requested() ) return -1;
            int First = -1;
            for( unsigned I = 0; I < File.context_->nb_streams; ++I )
            {
                const auto* Stream = File.context_->streams[I];
                if( Stream->codecpar->codec_type != AVMEDIA_TYPE_AUDIO ) continue;
                if( Stream->disposition & AV_DISPOSITION_DEFAULT ) return int( I );
                if( First < 0 ) First = int( I );
            }
            return First;
        }

        std::optional<double> validGain( double Db )
        {
            if( std::abs( Db ) <= 51 ) return Db;
            return {};
        }

        std::optional<double> readTag( const AVFormatContext& File, const AVStream& Audio, const char* Key, const char* R128, bool Album )
        {
            const auto* Codec = Audio.codecpar;
            for( const auto* Name : { Key, R128 } )
            {
                if( Name == R128 && Codec->codec_id != AV_CODEC_ID_OPUS ) continue;
                for( const auto* Tags : { File.metadata, Audio.metadata } )
                {
                    const auto* Entry = av_dict_get( Tags, Name, nullptr, 0 );
                    if( !Entry ) continue;
                    auto Value = QString::fromUtf8( Entry->value ).trimmed();
                    bool Ok = false;
                    if( Name == R128 )
                    {
                        const auto Db = Value.toInt( &Ok ) / 256.0 + 5.0;
                        if( Ok ) return validGain( Db );
                        continue;
                    }
                    if( Value.endsWith( "dB", Qt::CaseInsensitive ) ) Value.chop( 2 );
                    const auto Db = Value.replace( ',', '.' ).toDouble( &Ok );
                    if( Ok ) return validGain( Db );
                }
            }
            // LAME 머리말처럼 문자열 태그 없이 스트림에만 붙은 값도 있다.
            const auto* Side = av_packet_side_data_get( Codec->coded_side_data, Codec->nb_coded_side_data, AV_PKT_DATA_REPLAYGAIN );
            if( !Side || Side->size < sizeof( AVReplayGain ) ) return {};
            const auto* Gain = reinterpret_cast<const AVReplayGain*>( Side->data );
            return validGain( ( Album ? Gain->album_gain : Gain->track_gain ) / 100000.0 );
        }

        int channel( const AVChannelLayout& Layout, int Index )
        {
            if( Layout.order == AV_CHANNEL_ORDER_UNSPEC )
                return Index == 0 ? EBUR128_LEFT : Index == 1 ? EBUR128_RIGHT : EBUR128_UNUSED;
            switch( av_channel_layout_channel_from_index( &Layout, Index ) )
            {
                case AV_CHAN_FRONT_LEFT: return EBUR128_LEFT;
                case AV_CHAN_FRONT_RIGHT: return EBUR128_RIGHT;
                case AV_CHAN_LOW_FREQUENCY:
                case AV_CHAN_LOW_FREQUENCY_2:
                case AV_CHAN_UNUSED: return EBUR128_UNUSED;
                case AV_CHAN_BACK_LEFT:
                case AV_CHAN_SURROUND_DIRECT_LEFT: return EBUR128_LEFT_SURROUND;
                case AV_CHAN_BACK_RIGHT:
                case AV_CHAN_SURROUND_DIRECT_RIGHT: return EBUR128_RIGHT_SURROUND;
                case AV_CHAN_SIDE_LEFT: return EBUR128_Mp090;
                case AV_CHAN_SIDE_RIGHT: return EBUR128_Mm090;
                case AV_CHAN_BACK_CENTER: return EBUR128_Mp180;
                case AV_CHAN_WIDE_LEFT: return EBUR128_Mp060;
                case AV_CHAN_WIDE_RIGHT: return EBUR128_Mm060;
                default: return EBUR128_CENTER;
            }
        }

        struct DestroyMeter
        {
            void operator()( ebur128_state* State ) const { ebur128_destroy( &State ); }
        };

        class Meter
        {
        public:
            explicit Meter( const MeasureOptions* Options ) : options_( Options ) {}

            ~Meter()
            {
                swr_free( &convert_ );
                av_channel_layout_uninit( &layout_ );
            }

            bool Add( const AVFrame& Frame, int Skip, int Frames )
            {
                // HE-AAC는 실제 표본화율과 채널이 첫 프레임에서 드러나기도 한다.
                if( !convert_ || rate_ != Frame.sample_rate || format_ != Frame.format ||
                    av_channel_layout_compare( &layout_, &Frame.ch_layout ) != 0 )
                {
                    if( !FinishPart() ) return false;
                    swr_free( &convert_ );
                    av_channel_layout_uninit( &layout_ );
                    rate_ = Frame.sample_rate;
                    format_ = AVSampleFormat( Frame.format );
                    if( av_channel_layout_copy( &layout_, &Frame.ch_layout ) < 0 ||
                        swr_alloc_set_opts2( &convert_, &layout_, AV_SAMPLE_FMT_FLT, rate_,
                                             &layout_, format_, rate_, 0, nullptr ) < 0 || swr_init( convert_ ) < 0 ) return false;
                }
                buffer_.resize( size_t( Frame.nb_samples ) * layout_.nb_channels );
                auto* Data = reinterpret_cast<uint8_t*>( buffer_.data() );
                if( swr_convert( convert_, &Data, Frame.nb_samples, Frame.extended_data, Frame.nb_samples ) != Frame.nb_samples ) return false;
                const float* Samples = buffer_.data() + Skip * layout_.nb_channels;
                const int Step = ( rate_ + 5 ) / 10;
                while( Frames > 0 )
                {
                    if( !current_ )
                    {
                        current_.reset( ebur128_init( layout_.nb_channels, rate_, EBUR128_MODE_I ) );
                        if( !current_ ) return false;
                        for( int I = 0; I < layout_.nb_channels; ++I )
                            if( ebur128_set_channel( current_.get(), I, channel( layout_, I ) ) ) return false;
                    }
                    const int Count = std::min( Frames, Step - frames_ % Step );
                    const auto* Next = Samples + Count * layout_.nb_channels;
                    if( !bad_ )
                    {
                        // 비정상 표본은 필터 상태와 다음 블록까지 오염시키므로 넣기 전에 걸러 낸다.
                        bad_ = !std::all_of( Samples, Next, []( float Sample ) { return std::isfinite( Sample ); } );
                        if( !bad_ && ebur128_add_frames_float( current_.get(), Samples, Count ) ) return false;
                    }
                    frames_ += Count;
                    Samples = Next;
                    Frames -= Count;
                    if( !bad_ && frames_ % Step == 0 && !checkLevel() ) return false;
                    if( frames_ == Step * 100 && !FinishPart() ) return false;
                    // 40초 이하 Quick은 연속해서 읽는다. 최종 계산의 10초 경계는 그대로 둔다.
                    if( options_ && !bad_ && frames_ && frames_ % Step == 0 && acceptedUs_ >= 10 * AV_TIME_BASE )
                        reportPartial( av_rescale( frames_, AV_TIME_BASE, rate_ ) );
                }
                return true;
            }

            bool FinishPart()
            {
                if( !current_ ) return true;
                if( !bad_ && !checkLevel() ) return false;
                if( bad_ ) ++discarded_;
                else if( frames_ >= ( rate_ + 5 ) / 10 * 4 )
                {
                    // 전역 게이트에는 블록별 에너지만 필요하다. 끝난 조각의 큰 PCM 순환 버퍼를 줄인다.
                    if( ebur128_change_parameters( current_.get(), 1, 1000 ) != EBUR128_SUCCESS ) return false;
                    parts_.push_back( std::move( current_ ) );
                    acceptedUs_ += av_rescale( frames_, AV_TIME_BASE, rate_ );
                    if( options_ ) reportPartial( 0 );
                }
                current_.reset();
                frames_ = 0;
                bad_ = false;
                return true;
            }

            LoudnessResult Result( bool Estimated, qint64 ExtraUs = 0 ) const
            {
                if( parts_.empty() || discarded_ > parts_.size() || ( Estimated && acceptedUs_ + ExtraUs < 15 * AV_TIME_BASE ) ) return {};
                std::vector<ebur128_state*> States;
                for( const auto& Part : parts_ ) States.push_back( Part.get() );
                if( ExtraUs ) States.push_back( current_.get() );
                double Lufs = 0;
                if( ebur128_loudness_global_multiple( States.data(), States.size(), &Lufs ) || !std::isfinite( Lufs ) ) return {};
                return { true, false, Lufs, Estimated, av_rescale( acceptedUs_ + ExtraUs, 1000, AV_TIME_BASE ) };
            }

        private:
            void reportPartial( qint64 ExtraUs )
            {
                if( acceptedUs_ + ExtraUs < 15 * AV_TIME_BASE ) return;
                const auto Partial = Result( true, ExtraUs );
                if( !Partial.success_ ) return;
                options_->interim_( Partial );
                options_ = nullptr;
            }

            const MeasureOptions* options_;
            bool checkLevel()
            {
                double Momentary = 0;
                if( ebur128_loudness_momentary( current_.get(), &Momentary ) ) return false;
                bad_ = std::isnan( Momentary ) || Momentary > 3;
                return true;
            }

            AVChannelLayout layout_{};
            AVSampleFormat format_ = AV_SAMPLE_FMT_NONE;
            SwrContext* convert_ = nullptr;
            std::vector<float> buffer_;
            int rate_ = 0, frames_ = 0;
            bool bad_ = false;
            qint64 acceptedUs_ = 0;
            size_t discarded_ = 0;
            using State = std::unique_ptr<ebur128_state, DestroyMeter>;
            State current_;
            std::vector<State> parts_;
        };

        struct Decoder
        {
            AVFormatContext* file_;
            AVStream* audio_;
            AVCodecContext* codec_ = nullptr;
            AVPacket* packet_ = av_packet_alloc();
            AVFrame* frame_ = av_frame_alloc();
            // 구간 순서와 관계없이 이미 반영한 패킷 범위와 겹치면 멈춘다.
            std::vector<std::pair<qint64, qint64>> ranges_;

            ~Decoder()
            {
                av_frame_free( &frame_ );
                av_packet_free( &packet_ );
                avcodec_free_context( &codec_ );
            }

            bool Open( const AVCodec* Codec )
            {
                codec_ = avcodec_alloc_context3( Codec );
                if( !codec_ || !packet_ || !frame_ || avcodec_parameters_to_context( codec_, audio_->codecpar ) < 0 ) return false;
                codec_->pkt_timebase = audio_->time_base;
                return avcodec_open2( codec_, Codec, nullptr ) >= 0;
            }

            bool Read( Meter& Output, qint64 BeginMs, qint64 EndMs, bool Quick, std::stop_token Stop )
            {
                const auto Base = audio_->time_base;
                const auto Origin = audio_->start_time == AV_NOPTS_VALUE ? 0 : audio_->start_time;
                // 직전 구간에서 파일 끝까지 디코더를 비웠거나 이동이 중단됐을 수 있다.
                avcodec_flush_buffers( codec_ );
                av_frame_unref( frame_ );
                if( BeginMs > 0 || Quick )
                {
                    // MP3 비트 저장소와 Opus 디코더를 채울 여유를 두고 앞에서부터 버린다.
                    const auto Seek = av_rescale_q( std::max<qint64>( 0, BeginMs - 1000 ), { 1, 1000 }, Base );
                    if( av_seek_frame( file_, audio_->index, av_sat_add64( Origin, Seek ), AVSEEK_FLAG_BACKWARD ) < 0 ) return Quick;
                }
                const auto Previous = ranges_.size();
                qint64 Position = 0, Begin = 0, End = 0;
                int Rate = 0;
                while( !Stop.stop_requested() )
                {
                    const int Status = av_read_frame( file_, packet_ );
                    if( Status < 0 && Status != AVERROR_EOF ) return false;
                    if( Status >= 0 && packet_->stream_index != audio_->index )
                    {
                        av_packet_unref( packet_ );
                        continue;
                    }
                    const auto PacketPosition = packet_->pos;
                    const int Sent = avcodec_send_packet( codec_, Status < 0 ? nullptr : packet_ );
                    av_packet_unref( packet_ );
                    if( Sent == AVERROR_INVALIDDATA && Status >= 0 ) continue;
                    if( Sent < 0 ) return false;
                    while( !Stop.stop_requested() )
                    {
                        const int Received = avcodec_receive_frame( codec_, frame_ );
                        if( Received == AVERROR( EAGAIN ) || Received == AVERROR_EOF || Received == AVERROR_INVALIDDATA ) break;
                        if( Received < 0 ) return false;
                        const int Frames = frame_->nb_samples;
                        const int Channels = frame_->ch_layout.nb_channels;
                        if( frame_->sample_rate < 4000 || frame_->sample_rate > 768000 || Channels < 1 || Channels > 64 ||
                            Frames < 1 || Frames > 16 * 1024 * 1024 / Channels ) return false;
                        // 같은 표본화율 동안은 표본 수로 진행하고, 바뀔 때만 위치와 구간 경계를 환산한다.
                        if( Rate != frame_->sample_rate )
                        {
                            const int OldRate = Rate;
                            Rate = frame_->sample_rate;
                            Begin = av_rescale( BeginMs, Rate, 1000 );
                            End = EndMs < 0 ? INT64_MAX : av_rescale( EndMs, Rate, 1000 );
                            if( OldRate ) Position = av_rescale( Position, Rate, OldRate );
                            else if( BeginMs > 0 || Quick )
                            {
                                if( frame_->best_effort_timestamp == AV_NOPTS_VALUE ) return Quick;
                                Position = av_rescale_q( av_sat_sub64( frame_->best_effort_timestamp, Origin ), Base, { 1, Rate } );
                                if( Position > Begin || Position < -Rate ) return Quick;
                            }
                        }
                        const auto Next = av_sat_add64( Position, Frames );
                        if( Next > Begin )
                        {
                            // 길이가 과대 추정된 VBR에서 여러 번 같은 끝부분으로 이동해도 한 번만 센다.
                            if( Quick && PacketPosition >= 0 )
                            {
                                for( size_t I = 0; I < Previous; ++I )
                                    if( ranges_[I].first <= PacketPosition && PacketPosition <= ranges_[I].second )
                                        return Output.FinishPart();
                                if( ranges_.size() == Previous ) ranges_.emplace_back( PacketPosition, PacketPosition );
                                else ranges_.back().second = PacketPosition;
                            }
                            const int Skip = int( std::max<qint64>( 0, Begin - Position ) );
                            if( !Output.Add( *frame_, Skip, int( std::min( Next, End ) - Position ) - Skip ) ) return false;
                        }
                        av_frame_unref( frame_ );
                        Position = Next;
                        if( Position >= End ) return Output.FinishPart();
                    }
                    if( Status < 0 ) return Output.FinishPart();
                }
                return false;
            }
        };
    }

    GainTags ReadGainTags( const QString& Path, std::stop_token Stop )
    {
        media::InputFile File;
        const int Index = openAudio( File, Path, Stop, nullptr );
        if( Index < 0 ) return {};
        const auto& Audio = *File.context_->streams[Index];
        return { readTag( *File.context_, Audio, "REPLAYGAIN_TRACK_GAIN", "R128_TRACK_GAIN", false ),
                 readTag( *File.context_, Audio, "REPLAYGAIN_ALBUM_GAIN", "R128_ALBUM_GAIN", true ) };
    }

    LoudnessResult MeasureLoudness( const QString& Path, qint64 BeginMs, qint64 EndMs, MeasureMode Mode,
                                    std::stop_token Stop, const MeasureOptions& Options )
    {
        const auto Failed = [&] { return LoudnessResult{ false, Stop.stop_requested() }; };
        if( BeginMs < 0 || BeginMs > INT64_MAX / 1000 || EndMs > INT64_MAX / 1000 ||
            ( EndMs != -1 && EndMs <= BeginMs ) ) return Failed();
        NetworkInput Network( Options, Stop );
        media::InputFile File;
        const AVCodec* Codec = nullptr;
        const int Index = openAudio( File, Path, Stop, &Codec, Options.network_ ? &Network : nullptr );
        if( Index < 0 || !Codec ) return Failed();
        Decoder Input{ File.context_, File.context_->streams[Index] };
        if( !Input.Open( Codec ) ) return Failed();
        Meter Output( Mode == MeasureMode::Quick && Options.interim_ ? &Options : nullptr );
        const auto Length = EndMs < 0 ? File.context_->duration / 1000 - BeginMs : EndMs - BeginMs;
        if( Mode == MeasureMode::Quick && EndMs < 0 && File.context_->duration <= 0 ) return Failed();
        const bool Quick = Mode == MeasureMode::Quick && Length > 40000;
        if( Quick )
        {
            // 처음 세 구간만으로도 곡의 앞·중간·뒤를 포함한다.
            for( int I : { 2, 4, 6, 1, 3, 5 } )
            {
                const auto Start = BeginMs + av_rescale( Length - 30000, I, 7 ) + ( I - 1 ) * 5000;
                if( Stop.stop_requested() || !Input.Read( Output, Start, Start + 5000, true, Stop ) ) return Failed();
            }
        }
        else if( !Input.Read( Output, BeginMs, EndMs, false, Stop ) ) return Failed();
        return Stop.stop_requested() ? Failed() : Output.Result( Quick );
    }
}
