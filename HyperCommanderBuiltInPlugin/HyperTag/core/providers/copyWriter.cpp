#include "stdafx.h"
#include "copyWriter.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "../providerRegistry.hpp"
#include "../rawFields.hpp"
#include <textidentificationframe.h>
#include <matroskatag.h>
#include <apefile.h>
#include <wavpackfile.h>
#include <popularimeterframe.h>
#include <dsdifffile.h>
#include <dsdiffdiintag.h>
#include <QCryptographicHash>
#include <dsffile.h>
#include <mp4file.h>
#include <mp4tag.h>
#include <tvariant.h>
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <fileref.h>
#include <mpegfile.h>
#include <id3v1tag.h>
#include <id3v2tag.h>
#include <id3v2header.h>
#include <apetag.h>
#include <wavfile.h>
#include <asftag.h>
#include <aifffile.h>
#include <infotag.h>
#include <tpropertymap.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <wincodec.h>
#include <wrl/client.h>
#include <QScopeGuard>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagCopy, "hc.tag.CopyWriter")

namespace hc::tag
{
    namespace {
        namespace TL = TagLib;

        // TagLib's Windows FileStream cannot adopt a descriptor. Never reopen
        // a path in the host. Move the tail backwards on growth, forwards on shrink.
        class CopyStream final : public TL::IOStream {
        public:
            CopyStream(HANDLE File, const QString& Format) : file_(File), name_(("copy."+Format).toStdWString())
            {
                LARGE_INTEGER Size{};
                good_ = GetFileSizeEx(file_,&Size) != 0;
                length_ = Size.QuadPart;
            }
            TL::FileName name() const override { return name_.c_str(); }
            bool readOnly() const override { return false; }
            bool isOpen() const override { return good_; }
            TL::offset_t length() override { return length_; }
            TL::offset_t tell() const override { return offset_; }
            void seek(TL::offset_t Delta, Position From) override
            {
                const auto Base = From==Beginning ? 0 : From==Current ? offset_ : length_;
                offset_ = Delta < -Base ? 0 : Delta > length_-Base ? length_ : Base+Delta;
            }
            TL::ByteVector readBlock(size_t Count) override
            {
                const auto N = qMin<quint64>(Count,length_-offset_);
                if (!N || !good_) return {};
                if (N > 64*1024*1024) { good_=false; return {}; }
                TL::ByteVector Bytes(unsigned(N),0);
                DWORD Read{};
                if (!position(offset_) || !ReadFile(file_,Bytes.data(),DWORD(N),&Read,nullptr) || Read!=N) {
                    good_=false;
                    return {};
                }
                offset_ += N;
                return Bytes;
            }
            void writeBlock(const TL::ByteVector& Bytes) override
            {
                DWORD Written{};
                if (!position(offset_) || !WriteFile(file_,Bytes.data(),Bytes.size(),&Written,nullptr) || Written!=Bytes.size()) {
                    good_=false;
                    return;
                }
                offset_ += Written;
                length_ = qMax(offset_,length_);
            }
            void truncate(TL::offset_t Size) override
            {
                if (Size<0 || !position(Size) || !SetEndOfFile(file_)) good_=false;
                else { length_=Size; offset_=qMin(offset_,Size); }
            }
            void removeBlock(TL::offset_t Start,size_t Count) override { insert({},Start,Count); }
            void insert(const TL::ByteVector& Data, TL::offset_t Start,size_t Replace) override
            {
                if (Start<0 || Start>length_ || Replace>quint64(length_-Start)) { good_=false; return; }
                const auto Delta = qint64(Data.size())-qint64(Replace);
                const auto End = length_+Delta;
                const auto Tail = Start+qint64(Replace);
                for (auto Left = length_-Tail; good_ && Delta && Left>0;) {
                    const auto N = qMin<qint64>(Left,1<<20);
                    const auto At = Delta>0 ? Tail+Left-N : End-Delta-Left;
                    offset_=At;
                    const auto Bytes = readBlock(size_t(N));
                    offset_=At+Delta;
                    writeBlock(Bytes);
                    Left-=N;
                }
                offset_=Start;
                if (!Data.isEmpty()) writeBlock(Data);
                if (Delta<0) truncate(End);
            }
        private:
            bool position(qint64 At)
            {
                LARGE_INTEGER Pos{};
                Pos.QuadPart=At;
                return good_ && SetFilePointerEx(file_,Pos,nullptr,FILE_BEGIN);
            }
            HANDLE file_;
            std::wstring name_;
            qint64 length_=0, offset_=0;
            bool good_=false;
        };

        quint32 crc(QByteArrayView Block);

        // These containers also have a legacy title outside the TagLib tag.
        // Never publish conflicting titles. Retire only a matching, bounded
        // legacy element, leaving all offsets (including SeekHead) unchanged.
        bool legacyTitle(HANDLE File, CopyStream& Stream, const QString& Format, const QByteArray& Old)
        {
            if (Old.isEmpty()) return true;
            if (Format=="mov") {
                auto Find=[&](qint64 At,qint64 End,const QByteArray& Type) -> std::pair<qint64,qint64> {
                    while (At<=End-8) {
                        const auto H=bytesAt(File,At,8);
                        if (H.size()!=8) return {-1,0};
                        const qint64 Size=qFromBigEndian<quint32>(H.data());
                        if (Size<8 || Size>End-At) return {-1,0};
                        if (H.mid(4)==Type) return {At,Size};
                        At+=Size;
                    }
                    return {0,0};
                };
                const auto [Movie,Length]=Find(0,Stream.length(),"moov");
                if (!Length) return false;
                const auto [Udta,N]=Find(Movie+8,Movie+Length,"udta");
                if (!N) return Udta==0;
                const auto [At,Size]=Find(Udta+8,Udta+N,"\xa9nam");
                if (!Size) return At==0;
                if (Size!=Old.size()+12 || bytesAt(File,At+12,Old.size())!=Old) return false;
                Stream.seek(At+4,TL::IOStream::Beginning);
                Stream.writeBlock(TL::ByteVector("free",4)+TL::ByteVector(unsigned(Size-8),0));
            } else if (Format=="mkv") {
                qint64 At=0;
                auto Vint=[&](bool Id)->qint64 {
                    const auto H=bytesAt(File,At,1);
                    if (H.isEmpty() || !H[0]) return -1;
                    int Mask=128,N=1;
                    while (!(H[0]&Mask)) { Mask>>=1; ++N; }
                    const auto B=bytesAt(File,At,N);
                    if (B.size()!=N || (Id && N>4)) return -1;
                    At+=N;
                    qint64 V=uchar(B[0]) & (Id ? 255 : Mask-1);
                    for (int I=1; I<N; ++I) V=V*256+uchar(B[I]);
                    return V;
                };
                while (At<Stream.length()) {
                    const auto Id=Vint(true), N=Vint(false);
                    if (Id<0 || N<0 || N>Stream.length()-At) return false;
                    if (Id==0x18538067) continue;
                    if (Id!=0x1549a966) { At+=N; continue; }
                    const auto Begin=At, End=At+N;
                    auto Info=bytesAt(File,Begin,N);
                    if (Info.size()!=N) return false;
                    bool Checksum=false, Found=false;
                    while (At<End) {
                        const auto Start=At;
                        const auto Key=Vint(true), Size=Vint(false);
                        if (Key<0 || Size<0 || Size>End-At) return false;
                        if (Key==0xbf) {
                            if (Start!=Begin || At!=Begin+2 || Size!=4) return false;
                            Checksum=true;
                        }
                        if (Key==0x7ba9) {
                            if (Found || Size!=Old.size() || Info.mid(At-Begin,Size)!=Old) return false;
                            const auto Span=At+Size-Start;
                            if (Span<3 || Span>16385) return false;
                            Info[Start-Begin]=char(0xec);
                            qToBigEndian<quint16>(quint16(0x4000+Span-3),Info.data()+Start-Begin+1);
                            std::memset(Info.data()+Start-Begin+3,0,Span-3);
                            Found=true;
                        }
                        At+=Size;
                    }
                    if (Found) {
                        if (Checksum) qToLittleEndian<quint32>(crc(QByteArrayView(Info).sliced(6)),Info.data()+2);
                        Stream.seek(Begin,TL::IOStream::Beginning);
                        Stream.writeBlock({Info.constData(),unsigned(Info.size())});
                    }
                    break;
                }
            }
            Stream.seek(0,TL::IOStream::Beginning);
            return Stream.isOpen();
        }

        bool aiff(CopyStream& Stream, const QByteArray& Id, QByteArray Value)
        {
            const auto End=Stream.length();
            for (qint64 At=12; At<=End-8;) {
                Stream.seek(At,TL::IOStream::Beginning);
                const auto H=Stream.readBlock(8);
                if (H.size()!=8) return false;
                const qint64 N=qFromBigEndian<quint32>(H.data()+4);
                if (N>End-At-8) return false;
                if (QByteArray(H.data(),4)==Id) {
                    QByteArray Bytes;
                    if (!Value.isEmpty()) {
                        Bytes=Id+QByteArray(4,0)+Value;
                        qToBigEndian<quint32>(quint32(Value.size()),Bytes.data()+4);
                        if (Value.size()%2) Bytes+='\0';
                    }
                    Stream.insert({Bytes.data(),unsigned(Bytes.size())},At,size_t(N+8+(N&1)));
                    if (Stream.length()-8>UINT32_MAX) return false;
                    Stream.seek(4,TL::IOStream::Beginning);
                    Stream.writeBlock(TL::ByteVector::fromUInt(unsigned(Stream.length()-8),true));
                    return Stream.isOpen();
                }
                At+=8+N+(N&1);
            }
            return true; // No legacy chunk. The ID3 tag still carries the value.
        }

        bool pictures(TL::FileRef& Ref, TL::ID3v2::Tag* Id3, const Values& Items, const QJsonObject& Policy)
        {
            const auto Existing=Id3 ? Id3->complexProperties("PICTURE") : Ref.complexProperties("PICTURE");
            const auto Section=reinterpret_cast<HANDLE>(Policy["pictureHandle"].toString().toULongLong());
            const int Size=Policy["pictureSize"].toInt();
            if (Size<0 || Size>meta::limits::IndexReadBytes) return false;
            auto* View=Size ? static_cast<const char*>(MapViewOfFile(Section,FILE_MAP_READ,0,0,Size)) : nullptr;
            const auto Release=qScopeGuard([&]{ if (View) UnmapViewOfFile(View); });
            if (Size && !View) return false;
            TL::List<TL::VariantMap> Result;
            for (const auto& Value : Items) {
                const auto& Art=std::get<meta::BinaryRef>(Value.value_);
                TL::VariantMap Picture;
                for (const auto& Old : Existing) {
                    const auto Data=Old["data"].toByteVector();
                    const auto Type=Old["pictureType"].toString();
                    if (Data.size()==Art.size_ && (Type.isEmpty() || Type==TL::String(Art.id_.toStdWString())) &&
                        QCryptographicHash::hash(QByteArrayView(Data.data(),Data.size()),QCryptographicHash::Sha256)==Art.sha256_) {
                        Picture=Old;
                        break;
                    }
                }
                if (Picture.isEmpty()) {
                    for (const QJsonValue Part : Policy["pictures"].toArray()) {
                        const int Offset=Part["offset"].toInt(-1);
                        if (!View || Offset<0 || Art.size_>Size-Offset ||
                            Part["digest"].toString()!=QString::fromLatin1(Art.sha256_.toHex())) continue;
                        if (QCryptographicHash::hash(QByteArrayView(View+Offset,Art.size_),QCryptographicHash::Sha256)!=Art.sha256_)
                            return false;
                        Picture.insert("data",TL::ByteVector(View+Offset,unsigned(Art.size_)));
                        Picture.insert("pictureType",TL::String(Art.id_.toStdWString()));
                        Picture.insert("mimeType",TL::String(Art.mime_.toStdWString()));
                        Picture.insert("fileName",TL::String(Art.mime_=="image/png" ? "cover.png" : "cover.jpg"));
                        break;
                    }
                }
                if (Picture.isEmpty()) return false;
                Result.append(Picture);
            }
            return Id3 ? Id3->setComplexProperties("PICTURE",Result) : Ref.setComplexProperties("PICTURE",Result);
        }

        bool rawAudio(TL::FileRef& Ref,TL::ID3v2::Tag* Id3,const meta::RawKey& Key,const Values& Items)
        {
            const TL::String Name(Key.name_.toStdWString());
            TL::StringList Parts;
            for (const auto& Value : Strings(Items)) Parts.append(TL::String(Value.toStdWString()));
            if (Key.scheme_=="id3v2" && Id3) {
                using namespace TL::ID3v2;
                if (Key.name_.startsWith("TXXX:")) {
                    const TL::String Desc(Key.name_.mid(5).toStdWString());
                    while (auto* Old=UserTextIdentificationFrame::find(Id3,Desc)) Id3->removeFrame(Old);
                    if (!Parts.isEmpty()) Id3->addFrame(new UserTextIdentificationFrame(Desc,Parts));
                } else {
                    const TL::ByteVector Id(Key.name_.toLatin1().constData(),4);
                    Id3->removeFrames(Id);
                    if (!Parts.isEmpty()) {
                        auto* Frame=new TextIdentificationFrame(Id,TL::String::UTF8);
                        Frame->setText(Parts);
                        Id3->addFrame(Frame);
                    }
                }
                return true;
            }
            if (Key.scheme_=="ape") {
                TL::APE::Tag* Tag=nullptr;
                if (auto* A=dynamic_cast<TL::APE::File*>(Ref.file())) Tag=A->APETag(true);
                if (auto* W=dynamic_cast<TL::WavPack::File*>(Ref.file())) Tag=W->APETag(true);
                if (!Tag) return false;
                if (Tag->itemListMap().contains(Name.upper())) {
                    const auto Item=Tag->itemListMap()[Name.upper()];
                    if (Item.type()!=TL::APE::Item::Text || Item.isReadOnly()) return false;
                }
                Tag->removeItem(Name);
                if (!Parts.isEmpty()) Tag->setItem(Name,TL::APE::Item(Name,Parts));
                return true;
            }
            if (auto* Mp4=dynamic_cast<TL::MP4::File*>(Ref.file())) {
                Mp4->tag()->removeItem(Name);
                if (!Parts.isEmpty()) Mp4->tag()->setItem(Name,TL::MP4::Item(Parts));
                return true;
            }
            if (auto* Tag=dynamic_cast<TL::ASF::Tag*>(Ref.tag())) {
                if (Key.name_=="Title" || Key.name_=="Author") {
                    if (Parts.size()>1) return false;
                    const auto Text=Parts.isEmpty() ? TL::String() : Parts.front();
                    if (Key.name_=="Title") Tag->setTitle(Text);
                    else Tag->setArtist(Text);
                } else {
                    for (const auto& Old : Tag->attribute(Name))
                        if (Old.type()!=TL::ASF::Attribute::UnicodeType || Old.language() || Old.stream()) return false;
                    Tag->removeItem(Name);
                    for (const auto& Part : Parts) Tag->addAttribute(Name,Part);
                }
                return true;
            }
            if (auto* Tag=dynamic_cast<TL::Matroska::Tag*>(Ref.tag())) {
                using Simple=TL::Matroska::SimpleTag;
                const auto Target=Simple::TargetTypeValue(Key.target_);
                const auto Existing=Tag->simpleTagsList();
                for (int I=int(Existing.size())-1;I>=0;--I) {
                    const auto& Old=Existing[I];
                    if (Old.name()!=Name || Old.targetTypeValue()!=Target) continue;
                    if (Old.type()!=Simple::StringType || Old.trackUid() || Old.chapterUid() ||
                        Old.editionUid() || Old.attachmentUid() || !Old.defaultLanguageFlag() ||
                        (!Old.language().isEmpty() && Old.language()!="und")) return false;
                    Tag->removeSimpleTag(unsigned(I));
                }
                for (const auto& Part : Parts) Tag->addSimpleTag(Simple(Name,Part,Target));
                return true;
            }
            return false;
        }

        bool audio(CopyStream& Stream, const FieldMap& Fields, const QJsonObject& Policy)
        {
            TL::FileRef Ref(&Stream,false,TL::AudioProperties::Accurate);
            if (Ref.isNull() || !Ref.file()->isValid()) return false;
            auto* M=dynamic_cast<TL::MPEG::File*>(Ref.file());
            auto* Wave=dynamic_cast<TL::RIFF::WAV::File*>(Ref.file());
            auto* Aiff=dynamic_cast<TL::RIFF::AIFF::File*>(Ref.file());
            auto* Dff=dynamic_cast<TL::DSDIFF::File*>(Ref.file());
            auto* Mp4=dynamic_cast<TL::MP4::File*>(Ref.file());
            auto* Asf=dynamic_cast<TL::ASF::Tag*>(Ref.tag());
            auto* Id3=M ? M->ID3v2Tag(true) : Wave ? Wave->ID3v2Tag() :
                Dff ? Dff->ID3v2Tag(true) : dynamic_cast<TL::ID3v2::Tag*>(Ref.tag());
            const auto Version=Policy["version"].toInt();
            if (M && M->hasID3v2Tag() && !Version && Id3->header()->majorVersion()!=4) return false;
            auto Map=Id3 ? Id3->properties() : Ref.properties();
            const bool SeedWave=Wave && Wave->hasInfoTag() && !Wave->hasID3v2Tag();
            if (SeedWave) Map=Wave->InfoTag()->properties();
            // TagLib puts the first short ASF value in Extended Content Description,
            // and subsequent ones in Header Extension. Respect the file's object order.
            bool ExtensionFirst=false;
            if (Asf) {
                Stream.seek(30,TL::IOStream::Beginning);
                for (int I=0;I<4096 && Stream.tell()+24<=Stream.length();++I) {
                    const auto Header=Stream.readBlock(24);
                    if (Header.size()!=24) break;
                    const auto Id=QByteArray(Header.data(),16).toHex();
                    if (Id=="b503bf5f2ea9cf118ee300c00c205365") { ExtensionFirst=true; break; }
                    if (Id=="40a4d0d207e3d21197f000a0c95ea850") break;
                    const auto Size=qFromLittleEndian<quint64>(Header.data()+16);
                    if (Size<24 || Size>quint64(Stream.length()-Stream.tell()+24)) break;
                    Stream.seek(Stream.tell()+Size-24,TL::IOStream::Beginning);
                }
            }
            if (M && Policy["removeApe"].toBool() && M->hasAPETag()) {
                const auto Ape=M->APETag()->properties();
                for (const auto& Pair : Ape)
                    if (!Map.contains(Pair.first)) Map.insert(Pair.first,Pair.second);
                if (!M->strip(TL::MPEG::File::APE)) return false;
            }
            const auto Legacy=[&](TL::Tag* Tag, const QString& Key, const QString& S, bool Short) {
                if (!Tag) return false;
                if (Key!="tag.title" && Key!="tag.artist" && Key!="tag.album" && Key!="tag.comment" &&
                    Key!="tag.genre" && Key!="tag.year" && Key!="tag.track") return true;
                if (Short && (S.size()>30 || QString::fromLatin1(S.toLatin1())!=S)) return false;
                const TL::String Text(S.toStdWString());
                if (Key=="tag.title") Tag->setTitle(Text);
                if (Key=="tag.artist") Tag->setArtist(Text);
                if (Key=="tag.album") Tag->setAlbum(Text);
                if (Key=="tag.comment") Tag->setComment(Text);
                if (Key=="tag.genre") Tag->setGenre(Text);
                if (Key=="tag.year") Tag->setYear(S.toUInt());
                if (Key=="tag.track") Tag->setTrack(S.toUInt());
                return true;
            };
            bool ChangedMap=SeedWave;
            for (auto It=Fields.cbegin();It!=Fields.cend();++It) {
                const auto Key=It.key();
                if (Key=="tag.artwork") {
                    if (!pictures(Ref,Id3,It.value(),Policy)) return false;
                    continue;
                }
                if (const auto Raw=ParseRawId(Key)) {
                    if (Raw->scheme_=="vorbis") {
                        const TL::String Name(Raw->name_.toStdWString());
                        TL::StringList Parts;
                        for (const auto& Part : Strings(It.value())) Parts.append(TL::String(Part.toStdWString()));
                        if (Parts.isEmpty()) Map.erase(Name);
                        else if (!Map.replace(Name,Parts)) return false;
                        ChangedMap=true;
                    }
                    continue;
                }
                const auto Prop=AudioProperties().value(Key);
                if (Prop.isEmpty()) return false;
                auto Values=Strings(It.value());
                const auto S=Values.value(0);
                if (M && M->hasID3v1Tag() && !Policy["keepV1"].toBool() &&
                    !Legacy(M->ID3v1Tag(),Key,S,true)) return false;
                if (Dff && (Key=="tag.title" || Key=="tag.artist") && !Legacy(Dff->DIINTag(true),Key,S,false)) return false;
                if (Wave && Wave->hasInfoTag() && !Legacy(Wave->InfoTag(),Key,S,false)) return false;
                if (Key=="tag.year") continue; // DATE is the lossless value.
                if (Key=="tag.rating") {
                    const int Stars=S.toInt();
                    if (Id3) {
                        const auto List=Id3->frameList("POPM");
                        if (List.size()>1) return false;
                        if (S.isEmpty()) Id3->removeFrames("POPM");
                        else {
                            auto* Frame=List.isEmpty() ? new TL::ID3v2::PopularimeterFrame :
                                dynamic_cast<TL::ID3v2::PopularimeterFrame*>(List.front());
                            if (!Frame) return false;
                            if (List.isEmpty()) { Frame->setEmail("Windows Media Player 9 Series"); Id3->addFrame(Frame); }
                            constexpr int Scale[]={0,1,64,128,196,255};
                            Frame->setRating(Scale[Stars]);
                        }
                        continue;
                    }
                    if (Mp4) {
                        if (S.isEmpty()) Mp4->tag()->removeItem("rate");
                        else Mp4->tag()->setItem("rate",TL::MP4::Item(TL::StringList(TL::String::number(Stars*20))));
                        continue;
                    }
                    if (Asf) {
                        constexpr int Scale[]={0,1,25,50,75,99};
                        Asf->removeItem("WM/SharedUserRating");
                        if (!S.isEmpty()) Asf->setAttribute("WM/SharedUserRating",TL::String::number(Scale[Stars]));
                        continue;
                    }
                    if (!S.isEmpty()) Values={QString::number(Stars*20)};
                }
                if (Key=="tag.trackTotal" || Key=="tag.discTotal") continue;
                if (Key=="tag.track" || Key=="tag.disc") {
                    const auto Total=Strings(Fields.value(Key+"Total")).value(0);
                    const auto TotalKey=Key=="tag.track" ? "TRACKTOTAL" : "DISCTOTAL";
                    Map.erase(TotalKey);
                    Map.erase(Key=="tag.track" ? "TOTALTRACKS" : "TOTALDISCS");
                    if (!Total.isEmpty()) {
                        if (S.isEmpty() && !Mp4 && !Id3 && !Asf) Map[TotalKey]=TL::String(Total.toStdWString());
                        else Values={(S.isEmpty() ? QString("0") : S)+"/"+Total};
                    }
                }
                if (Asf && Key=="tag.title" && Asf->contains("title")) {
                    Asf->removeItem("title");
                    if (!S.isEmpty()) Asf->setAttribute("title",TL::String(S.toStdWString()));
                }
                const TL::String Name(Prop.toStdWString());
                TL::StringList Parts;
                for (const auto& Part : Values) Parts.append(TL::String(Part.toStdWString()));
                if (Asf && (Key=="tag.keywords" || Key.startsWith("tag.replayGain.") || Key.startsWith("tag.mb."))) {
                    const auto Attr=TL::String("WM/")+Name;
                    Asf->removeItem(Attr);
                    for (const auto& Part : Parts) Asf->addAttribute(Attr,Part);
                    continue;
                }
                if (Parts.isEmpty()) Map.erase(Name);
                else if (!Map.replace(Name,Parts)) return false;
                ChangedMap=true;
            }
            if (ChangedMap || Policy["removeApe"].toBool()) {
                const auto Ignored=Id3 ? Id3->setProperties(Map) : Ref.setProperties(Map);
                for (const auto& Pair : Ignored)
                    if (Fields.contains(AudioProperties().key(QString::fromStdWString(Pair.first.toWString())))) return false;
            }
            // Apply native keys after setProperties so unrelated mapping cannot erase them.
            for (auto It=Fields.cbegin();It!=Fields.cend();++It) {
                const auto Raw=ParseRawId(It.key());
                if (Raw && Raw->scheme_!="vorbis" && !rawAudio(Ref,Id3,*Raw,It.value())) return false;
            }
            if (M) {
                using F=TL::MPEG::File;
                const int Mask=F::ID3v2 | (M->hasID3v1Tag() && !Policy["keepV1"].toBool() ? F::ID3v1 : 0);
                return M->save(Mask,TL::File::StripNone,Version==3 ? TL::ID3v2::v3 : TL::ID3v2::v4,TL::File::DoNotDuplicate);
            }
            if (ExtensionFirst) {
                const auto Attributes=Asf->attributeListMap();
                for (const auto& Item : Attributes) {
                    if (Item.second.size()<2) continue;
                    // ASF saves every attribute again, including unchanged lists.
                    // Only the first short, global attribute goes to Extended Content.
                    auto Parts=Item.second;
                    bool Simple=true;
                    for (const auto& Part : Parts)
                        if (Part.language() || Part.stream() || Part.type()!=TL::ASF::Attribute::UnicodeType) Simple=false;
                    if (Simple) {
                        const auto Last=Parts.back();
                        Parts.erase(--Parts.end());
                        Parts.prepend(Last);
                        Asf->setAttribute(Item.first,Parts);
                    }
                }
            }
            if (!Ref.save()) return false;
            if (Aiff) {
                for (const auto& K : {QString("tag.title"),QString("tag.artist"),QString("tag.comment")}) {
                    if (!Fields.contains(K)) continue;
                    const auto Id=K=="tag.title" ? "NAME" : K=="tag.artist" ? "AUTH" : "ANNO";
                    if (!aiff(Stream,Id,Strings(Fields.value(K)).value(0).toUtf8())) return false;
                }
            }
            return true;
        }

        quint32 crc(QByteArrayView Block)
        {
            quint32 C=~0u;
            for (const auto B : Block) {
                C^=uchar(B);
                for (int Bit=0; Bit<8; ++Bit) C=(C>>1) ^ ((C&1) ? 0xedb88320u : 0);
            }
            return ~C;
        }

        bool png(HANDLE File, CopyStream& Stream, const QString& Key, const QString& Value)
        {
            const auto Raw=ParseRawId(Key);
            const QByteArray Name = Raw ? Raw->name_.toLatin1() : QByteArray(Key=="tag.title" ? "Title" : Key=="tag.comment" ? "Comment" :
                Key=="tag.copyright" ? "Copyright" : Key=="tag.artist" ? "Author" : Key=="xmp" ? "XML:com.adobe.xmp" : "");
            if (Name.isEmpty()) return false;
            qint64 Start=-1, Replace=0;
            for (qint64 At=8; At<=Stream.length()-12;) {
                const auto H=bytesAt(File,At,8);
                if (H.size()!=8) return false;
                const qint64 Size=qFromBigEndian<quint32>(H.data());
                if (Size>Stream.length()-At-12) return false;
                if (H.endsWith("IEND")) {
                    if (Start<0) Start=At;
                    break;
                }
                if (H.endsWith("tEXt") || H.endsWith("iTXt") || H.endsWith("zTXt")) {
                    if (bytesAt(File,At+8,Name.size()+1)==Name+'\0') {
                        if (Start>=0 || Size>Name.size()+65536 || H.endsWith("zTXt")) return false;
                        const auto Chunk=bytesAt(File,At+4,Size+8);
                        if (Chunk.size()!=Size+8 || crc(QByteArrayView(Chunk).first(Size+4))!=qFromBigEndian<quint32>(Chunk.data()+Size+4)) return false;
                        if (H.endsWith("iTXt") && Chunk.mid(4+Name.size(),5)!=QByteArray(5,0)) return false;
                        Start=At;
                        Replace=Size+12;
                    }
                }
                At+=Size+12;
            }
            if (Start<0) return false;
            QByteArray Chunk;
            if (!Value.isEmpty()) {
                const bool Latin=Key!="xmp" && QString::fromLatin1(Value.toLatin1())==Value;
                const auto Body=Latin ? "tEXt"+Name+'\0'+Value.toLatin1() : "iTXt"+Name+QByteArray(5,0)+Value.toUtf8();
                Chunk.resize(Body.size()+8);
                qToBigEndian<quint32>(quint32(Body.size()-4),Chunk.data());
                std::memcpy(Chunk.data()+4,Body.data(),Body.size());
                qToBigEndian<quint32>(crc(Body),Chunk.data()+4+Body.size());
            }
            Stream.insert({Chunk.constData(),unsigned(Chunk.size())},Start,size_t(Replace));
            return Stream.isOpen();
        }

        bool wic(HANDLE File, const QString& Format, const QString& Key, const QString& Value)
        {
            using Microsoft::WRL::ComPtr;
            const auto Raw=ParseRawId(Key);
            const auto Id=Raw ? ExifPaths().value(RawName(*Raw)) : Key=="tag.comment" ? 270 : Key=="tag.copyright" ? 33432 : 0;
            if (!QList<int>{270,271,272,33432,36867,42036}.contains(Id)) return false;
            if (QString::fromLatin1(Value.toLatin1())!=Value) return false;
            const auto Init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            const auto Finish=qScopeGuard([&] { if (SUCCEEDED(Init)) CoUninitialize(); });
            ComPtr<IWICImagingFactory> Factory;
            ComPtr<IWICBitmapDecoder> Decoder;
            ComPtr<IWICBitmapFrameDecode> Frame;
            ComPtr<IWICFastMetadataEncoder> Encoder;
            ComPtr<IWICMetadataQueryWriter> Writer;
            if (!SetFilePointerEx(File,{},nullptr,FILE_BEGIN) ||
                FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&Factory))) ||
                FAILED(Factory->CreateDecoderFromFileHandle(ULONG_PTR(File),nullptr,WICDecodeMetadataCacheOnDemand,&Decoder)) ||
                FAILED(Decoder->GetFrame(0,&Frame)) || FAILED(Factory->CreateFastMetadataEncoderFromFrameDecode(Frame.Get(),&Encoder)) ||
                FAILED(Encoder->GetMetadataQueryWriter(&Writer))) return false;
            const auto Query=((Format.startsWith("tif") ? QString("/ifd") : QString("/app1/ifd"))+
                (Id>33432 ? "/exif/" : "/")+QString("{ushort=%1}").arg(Id)).toStdWString();
            auto Bytes=Value.toLatin1();
            PROPVARIANT V{};
            V.vt=VT_LPSTR;
            V.pszVal=Bytes.data();
            return SUCCEEDED(Value.isEmpty() ? Writer->RemoveMetadataByName(Query.c_str()) :
                Writer->SetMetadataByName(Query.c_str(),&V)) && SUCCEEDED(Encoder->Commit());
        }
    }

    bool WriteMetadata(HANDLE File, const QJsonObject& Edit)
    {
        const auto Format=Edit["format"].toString(), Key=Edit["key"].toString(), Value=Edit["after"].toString();
        if (!writableCopy(File) || !Edit["after"].isString() || Value.contains(QChar::Null) || Value.toUtf8().size()>4096) return false;
        CopyStream Stream(File,Format);
        const auto Policy=Edit["options"].toObject();
        auto Fields=DecodeFields(Policy["fields"].toObject());
        if (!Fields) return false;
        if (Fields->isEmpty()) Fields->insert(Key,Value.isEmpty() ? Values{} : Values{{Value}});
        for (auto It=Fields->cbegin();It!=Fields->cend();++It) {
            if (!It.key().startsWith("tag.raw.")) continue;
            const auto Raw=ParseRawId(It.key());
            if (!Raw || !RawIssue(Format,*Raw).isEmpty() || !ValidValues(It.key(),It.value())) return false;
            for (const auto& Other : Fields->keys()) if (RawAlias(It.key(),Other)) return false;
        }
        if (Fields->contains("tag.title") && !legacyTitle(File,Stream,Format,
            Policy.value("oldTitle").toString(Edit["before"].toString()).toUtf8())) return false;
        if (Audio.Accepts(Format) && Format!="webm") return audio(Stream,*Fields,Policy) && Stream.isOpen();
        if (!Wic.Accepts(Format)) return false;
        if (Format!="png") {
            if (Fields->size()!=1 || Fields->cbegin().value().size()>1) return false;
            return wic(File,Format,Fields->cbegin().key(),Strings(Fields->cbegin().value()).value(0));
        }
        const auto Packet=Policy["packet"].toString();
        if (!Packet.isEmpty() && (Packet.toUtf8().size()>65500 || !png(File,Stream,"xmp",Packet))) return false;
        for (auto It=Fields->cbegin();It!=Fields->cend();++It) {
            const auto V=Strings(It.value());
            if (!Packet.isEmpty() && !QStringList{"tag.title","tag.artist","tag.comment","tag.copyright"}.contains(It.key())) continue;
            if ((Packet.isEmpty() && V.size()>1) || !png(File,Stream,It.key(),V.size()>1 ? QString() : V.value(0))) return false;
        }
        return true;
    }
}
