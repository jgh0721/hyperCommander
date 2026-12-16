#include "stdafx.h"
#include "providers.hpp"
#include "../providerRegistry.hpp"
#include "../tagEdits.hpp"
#include <dsdifffile.h>

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <fileref.h>
#include <tpropertymap.h>
#include <tvariant.h>
#include <mpegfile.h>
#include <id3v2tag.h>
#include <id3v2header.h>
#include <flacproperties.h>
#include <textidentificationframe.h>
#include <popularimeterframe.h>
#include <mp4file.h>
#include <mp4tag.h>
#include <apefile.h>
#include <apetag.h>
#include <wavpackfile.h>
#include <asffile.h>
#include <asftag.h>
#include <matroskatag.h>
#include <wavfile.h>
#include <infotag.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    namespace {
        namespace TL = TagLib;
        QString text(const TL::String& Value) { return QString::fromStdWString(Value.toWString()); }

        class Stream final : public TL::IOStream {
        public:
            Stream(Input& Source, const QString& Format)
                : input_(Source), name_(("input." + Format).toStdWString()), length_(Source.Size())
            {
                // TagLib walks every top-level fragment even without audio
                // properties. MP4 item lists are in moov, never in moof/mdat.
                if (length_>meta::limits::IndexReadBytes && (Format=="mp4" || Format=="mov" || Format=="m4v")) {
                    if (const auto End = MovieBox(Source).end_) length_ = End;
                }
            }
            TL::FileName name() const override { return name_.c_str(); }
            TL::ByteVector readBlock(size_t Count) override
            {
                const auto Data = input_.Bytes(offset_, qint64(qMin<size_t>(Count, length_-offset_)));
                offset_ += Data.size();
                return {Data.data(), unsigned(Data.size())};
            }
            bool readOnly() const override { return true; }
            bool isOpen() const override { return !input_.LastError(); }
            void seek(TL::offset_t Delta, Position From) override
            {
                const auto Base = From == Beginning ? 0 : From == Current ? offset_ : length();
                offset_ = Delta < -Base ? 0 : Delta > length() - Base ? length() : Base + Delta;
            }
            TL::offset_t tell() const override { return offset_; }
            TL::offset_t length() override { return length_; }
            void writeBlock(const TL::ByteVector&) override { input_.Fail(); }
            void insert(const TL::ByteVector&, TL::offset_t, size_t) override { input_.Fail(); }
            void removeBlock(TL::offset_t, size_t) override { input_.Fail(); }
            void truncate(TL::offset_t) override { input_.Fail(); }
        private:
            Input& input_;
            std::wstring name_;
            TL::offset_t length_, offset_ = 0;
        };

        void frames(const TL::ID3v2::Tag& Tag, Fields& Out)
        {
            for (const auto* Frame : Tag.frameList()) {
                const auto Id = Frame->frameID();
                auto Key = QString::fromLatin1(Id.data(), Id.size());
                if (const auto* Pop = dynamic_cast<const TL::ID3v2::PopularimeterFrame*>(Frame)) {
                    const int N = Pop->rating();
                    Out.Add("tag.rating", {qint64(N == 0 ? 0 : N < 32 ? 1 : N < 96 ? 2 : N < 160 ? 3 : N < 224 ? 4 : 5)});
                    Out.Raw("id3v2", Key, QString::number(N));
                } else if (const auto* Text = dynamic_cast<const TL::ID3v2::TextIdentificationFrame*>(Frame)) {
                    const auto* User = dynamic_cast<const TL::ID3v2::UserTextIdentificationFrame*>(Frame);
                    if (User) Key += ":" + text(User->description());
                    bool First = true;
                    for (const auto& Part : Text->fieldList()) {
                        if (!(First && User && User->description() == Part)) Out.Raw("id3v2", Key, text(Part));
                        First = false;
                    }
                } else if (Key != "APIC") Out.Raw("id3v2", Key, text(Frame->toString()));
            }
        }

        void mapProperty(const QString& Key, const QString& Value, Fields& Out)
        {
            static const QHash<QString, QString> Names{
                {"TITLE","title"},{"ARTIST","artist"},{"GENRE","genre"},{"ALBUM","album"},{"ALBUMARTIST","albumArtist"},
                {"COMMENT","comment"},{"COPYRIGHT","copyright"},{"KEYWORDS","keywords"},{"COMPOSER","composer"},
                {"LYRICS","lyrics"},{"DATE","date"},{"MUSICBRAINZ_TRACKID","mb.trackId"},{"MUSICBRAINZ_ALBUMID","mb.releaseId"},
                {"SHOW","video.show"},{"TVSHOW","video.show"},{"TMDBID","video.tmdbId"},{"IMDBID","video.imdbId"}};
            static const QHash<QString, QString> Numbers{
                {"TRACKNUMBER","track"},{"DISCNUMBER","disc"},{"TRACKTOTAL","trackTotal"},{"TOTALTRACKS","trackTotal"},
                {"DISCTOTAL","discTotal"},{"TOTALDISCS","discTotal"},{"YEAR","year"},{"DATE","year"},{"RATING","rating"},
                {"TVSEASON","video.season"},{"TVEPISODE","video.episode"}};
            static const QHash<QString, QString> Reals{
                {"BPM","bpm"},{"REPLAYGAIN_TRACK_GAIN","replayGain.trackGain"},{"REPLAYGAIN_ALBUM_GAIN","replayGain.albumGain"},
                {"REPLAYGAIN_TRACK_PEAK","replayGain.trackPeak"},{"REPLAYGAIN_ALBUM_PEAK","replayGain.albumPeak"}};
            if (Names.contains(Key))
                Out.Text("tag." + Names[Key], Value, Key == "ARTIST" || Key == "GENRE" || Key == "KEYWORDS");
            bool Ok = false;
            if (Numbers.contains(Key)) {
                const auto Id = "tag." + Numbers[Key];
                auto N = (Key == "DATE" ? Value.left(4) : Value.section('/',0,0)).toLongLong(&Ok);
                if (Key == "RATING" && N > 5) N = qRound64(qMin(N, 100LL) / 20.);
                if (Ok && N >= 0 && (N || (Id!="tag.track" && Id!="tag.disc") || !Value.contains('/'))) Out.Add(Id, {N});
                if (Id == "tag.track" || Id == "tag.disc") {
                    const auto Total = Value.section('/',1,1).toLongLong(&Ok);
                    if (Ok && Total >= 0) Out.Add(Id + "Total", {Total});
                }
            } else if (Reals.contains(Key)) {
                const auto Number = Value.trimmed().section(' ',0,0).toDouble(&Ok);
                if (Ok && std::isfinite(Number)) Out.Add("tag." + Reals[Key], {Number});
            }
        }
    }

    bool AudioTagLib(Input& Source, const QString& Format, Fields& Out)
    {
        Stream File(Source, Format);
        // Read-only Matroska Fast follows SeekHead (including tail Tags) without
        // walking each CuePoint. Frame indexes aren't needed for tag extraction.
        const bool Matroska = Format == "mkv" || Format == "webm";
        const bool Technical = !Source.FooterOnly() && !Matroska && !Video.Accepts(Format);
        TL::FileRef Ref(&File, Technical, TL::AudioProperties::Fast);
        if (Ref.isNull() || !Ref.file()->isValid() || Source.Status())
            return Source.Reject(Ref.isNull() ? "unrecognized" : "invalid");
        if (auto* Properties = Ref.audioProperties()) {
            if (const auto Ms = Properties->lengthInMilliseconds(); Ms > 0) Out.Add("tag.duration",{qint64(Ms)});
            if (const auto Hz=Properties->sampleRate(); Hz>0) Out.Raw("hc","SampleRate",QString::number(Hz));
            if (const auto* Flac=dynamic_cast<TL::FLAC::Properties*>(Properties); Flac && Flac->bitsPerSample()>0)
                Out.Raw("hc","BitDepth",QString::number(Flac->bitsPerSample()));
            if (const auto Rate = Properties->bitrate(); Rate > 0) Out.Add("tag.bitrate",{qint64(Rate)});
        }
        if (auto* Mp3 = dynamic_cast<TL::MPEG::File*>(Ref.file())) {
            if (Mp3->hasID3v2Tag()) {
                auto* Id3=Mp3->ID3v2Tag();
                Out.Raw("hc","TagFormat",QString("ID3v2.%1").arg(Id3->header()->majorVersion()));
                frames(*Id3, Out);
            }
        } else if (auto* Mp4 = dynamic_cast<TL::MP4::File*>(Ref.file())) {
            if (Mp4->tag()->contains("rate")) {
                const auto Item=Mp4->tag()->item("rate");
                const auto Text=Item.toStringList();
                const auto N=Text.isEmpty() ? Item.toInt() : Text.front().toInt();
                if (N>=0 && N<=100) Out.Add("tag.rating",{qRound64(N/20.)});
            }
            for (const auto& Item : Mp4->tag()->itemMap())
                for (const auto& Part : Item.second.toStringList()) Out.Raw("mp4", text(Item.first), text(Part));
        }
        if (auto* Dff=dynamic_cast<TL::DSDIFF::File*>(Ref.file())) {
            if (auto* Tag=Dff->ID3v2Tag()) frames(*Tag,Out);
        } else if (auto* Tag=dynamic_cast<TL::ID3v2::Tag*>(Ref.tag())) frames(*Tag,Out);
        if (auto* Mkv = dynamic_cast<TL::Matroska::Tag*>(Ref.tag())) {
            for (const auto& Item : Mkv->simpleTagsList())
                Out.Raw("mkv", text(Item.name()), text(Item.toString()), {}, int(Item.targetTypeValue()));
        }
        if (auto* Asf = dynamic_cast<const TL::ASF::Tag*>(Ref.tag())) {
            Out.Raw("asf","Title",text(Asf->title()));
            Out.Raw("asf","Author",text(Asf->artist()));
            for (const auto& Item : Asf->attributeListMap())
                for (const auto& Value : Item.second) {
                    const auto Name=text(Item.first), S=text(Value.toString());
                    Out.Raw("asf",Name,S);
                    if (Name=="WM/SharedUserRating") {
                        bool Ok=false;
                        const int N=S.toInt(&Ok);
                        if (Ok && N>=0 && N<=99) Out.Add("tag.rating",{qint64(!N ? 0 : N<13 ? 1 : N<38 ? 2 : N<63 ? 3 : N<88 ? 4 : 5)});
                    } else if (Name.startsWith("WM/") && AudioProperties().values().contains(Name.mid(3)))
                        mapProperty(Name.mid(3),S,Out);
                }
        }
        if (auto* Wav = dynamic_cast<TL::RIFF::WAV::File*>(Ref.file())) {
            if (Wav->hasID3v2Tag()) frames(*Wav->ID3v2Tag(),Out);
            if (Wav->hasInfoTag()) for (const auto& Item : Wav->InfoTag()->fieldListMap())
                Out.Raw("riff",QString::fromLatin1(Item.first.data(),Item.first.size()),text(Item.second));
        }
        if (Format == "aiff" || Format == "aif") {
            const auto Id3=Ref.properties();
            for (qint64 At = 12; At <= Source.Size()-8;) {
                const auto Header = Source.Bytes(At,8);
                if (Header.size() != 8) return false;
                const qint64 N = qFromBigEndian<quint32>(Header.data()+4);
                At += 8;
                if (N > Source.Size()-At) return false;
                const auto Key = Header.left(4);
                if (Key == "NAME" || Key == "AUTH" || Key == "ANNO") {
                    const auto V = QString::fromUtf8(Source.Bytes(At,N));
                    Out.Raw("aiff",Key,V);
                    if (!Id3.contains(Key=="NAME" ? "TITLE" : Key=="AUTH" ? "ARTIST" : "COMMENT"))
                        Out.Text(Key == "NAME" ? "tag.title" : Key == "AUTH" ? "tag.artist" : "tag.comment",V);
                }
                // ID3 and legacy chunks may follow audio data.
                At += N+(N&1);
            }
        }
        TL::APE::Tag* Ape = nullptr;
        if (auto* M = dynamic_cast<TL::MPEG::File*>(Ref.file())) Ape = M->APETag();
        if (auto* A = dynamic_cast<TL::APE::File*>(Ref.file())) Ape = A->APETag();
        if (auto* W = dynamic_cast<TL::WavPack::File*>(Ref.file())) Ape = W->APETag();
        if (Ape) {
            for (const auto& Item : Ape->itemListMap())
                for (const auto& Part : Item.second.values()) Out.Raw("ape", text(Item.second.key()), text(Part));
        }
        for (const auto& Pair : Ref.properties()) {
            const auto Key = text(Pair.first);
            for (const auto& Part : Pair.second) {
                const auto Value = text(Part);
                mapProperty(Key, Value, Out);
                if (Format == "flac" || Format == "ogg" || Format == "opus") Out.Raw("vorbis", Key, Value);
            }
        }
        if (Source.Media() && Source.Media()->picture) {
            for (const auto& Pic : Ref.complexProperties("PICTURE")) {
                const auto Data = Pic["data"].toByteVector();
                auto Mime=text(Pic["mimeType"].toString()).toLatin1();
                if (Mime.isEmpty()) Mime=Data.startsWith("\x89PNG") ? "image/png" : "image/jpeg";
                Mime+=";type="+text(Pic["pictureType"].toString()).toUtf8();
                if (!Source.Picture(Mime,
                        QByteArray::fromRawData(Data.data(), Data.size()))) break;
            }
        }
        return !Source.Status();
    }
}
