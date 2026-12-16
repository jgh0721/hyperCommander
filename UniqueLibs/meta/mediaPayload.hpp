#pragma once

#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagPatch.hpp"
#include <QCryptographicHash>
#include <stop_token>

namespace hc::meta
{
    // Independent container walk on HC's locked handles. The host never
    // chooses the ranges excluded from the payload comparison.
    class MediaPayload final
    {
    public:
        MediaPayload(HANDLE File, qint64 Size, std::stop_token Stop)
            : file_(File), size_(Size), stop_(Stop) {}

        QByteArray Digest(const QString& Ext, bool DropApe=false, bool EditPictures=false)
        {
            editPictures_=EditPictures;
            if (!scan(Ext,DropApe) || !hashed_ || stop_.stop_requested()) return {};
            return hash_.result();
        }

    private:
        QByteArray read(qint64 At, qint64 N)
        {
            if (At<0 || N<1 || At>size_-N || stop_.stop_requested()) return {};
            return tag::bytesAt(file_,At,N);
        }
        bool include(qint64 At, qint64 Count)
        {
            if (At<0 || Count<0 || At>size_-Count) return false;
            while (Count>0) {
                const auto N=qMin<qint64>(1<<20,Count);
                const auto Data=read(At,N);
                if (Data.size()!=N) return false;
                hash_.addData(Data);
                hashed_=true;
                Count-=N;
                At+=N;
            }
            return true;
        }
        bool scan(const QString& Ext,bool DropApe)
        {
            if (Ext=="mp3" || Ext=="wv" || Ext=="ape") {
                qint64 Start=0, End=size_;
                const auto Header=read(0,10);
                if (Header.startsWith("ID3")) {
                    if (Header.size()!=10 || (Header[5]&16)) return false;
                    for (int I=6; I<10; ++I) {
                        if (Header[I]&128) return false;
                        Start=128*Start+uchar(Header[I]);
                    }
                    Start+=10;
                }
                if (read(End-128,3)=="TAG") End-=128;
                if (DropApe || Ext!="mp3") {
                    const auto Footer=read(End-32,32);
                    if (Footer.startsWith("APETAGEX")) {
                        const auto N=qFromLittleEndian<quint32>(Footer.data()+12);
                        if (N<32 || N>End) return false;
                        End-=N;
                        if (read(End-32,8)=="APETAGEX") End-=32;
                    }
                }
                return include(Start,End-Start);
            }
            if (Ext=="flac") {
                for (qint64 At=4; At<=size_-4;) {
                    const auto H=read(At,4);
                    if (H.size()!=4) return false;
                    const auto N=qFromBigEndian<quint32>(H.data())&0xffffff;
                    if ((H[0]&127)!=4 && (H[0]&127)!=1 && !(editPictures_ && (H[0]&127)==6) && !include(At+4,N)) return false;
                    At+=N+4;
                    if (H[0]&128) return At<size_ && include(At,size_-At);
                }
                return false;
            }
            if (Ext=="ogg" || Ext=="opus") {
                qint64 Packet=0;
                for (qint64 At=0; At<size_;) {
                    const auto Page=read(At,27);
                    if (Page.size()!=27 || !Page.startsWith("OggS")) return false;
                    const auto N=uchar(Page[26]);
                    const auto Lacing=read(At+27,N);
                    if (Lacing.size()!=N) return false;
                    At+=27+N;
                    qint64 Begin=At;
                    for (const auto C : Lacing) {
                        const auto Bytes=uchar(C);
                        At+=Bytes;
                        if (At>size_) return false;
                        if (Bytes<255) {
                            if (Packet!=1 && !include(Begin,At-Begin)) return false;
                            Begin=At;
                            ++Packet;
                        }
                    }
                    if (Packet!=1 && !include(Begin,At-Begin)) return false;
                }
                return Packet>2;
            }
            if (Ext=="dsf") {
                const auto H=read(20,8);
                if (H.size()!=8) return false;
                const auto At=qFromLittleEndian<quint64>(H.data());
                return At>=28 && At<=quint64(size_) && include(28,At-28);
            }
            if (Ext=="wma") {
                const auto H=read(16,8);
                if (H.size()!=8) return false;
                const auto At=qFromLittleEndian<quint64>(H.data());
                return At<quint64(size_) && include(At,size_-At);
            }
            if (Ext=="heic" || Ext=="heif" || Ext=="avif") return heif();
            if (Ext=="mkv") return matroska();
            if (Ext=="tif" || Ext=="tiff") return tiff();
            if (Ext=="jpg" || Ext=="jpeg") {
                for (qint64 At=2; At<size_-3;) {
                    const auto H=read(At,4);
                    if (H.size()!=4 || uchar(H[0])!=255) return false;
                    if (uchar(H[1])==0xda) return include(At,size_-At);
                    const auto N=2+qFromBigEndian<quint16>(H.data()+2);
                    if (N<4 || (uchar(H[1])!=0xe1 && !include(At,N))) return false;
                    At+=N;
                }
                return false;
            }
            const bool Png=Ext=="png", Wave=Ext=="wav", Dff=Ext=="dff", Webp=Ext=="webp";
            const bool Riff=Wave || Webp || Dff || Ext=="aiff" || Ext=="aif";
            qint64 At=Png ? 8 : Dff ? 16 : Riff ? 12 : 0;
            while (At<size_) {
                const auto H=read(At,Dff ? 12 : 8);
                if (H.size()!=(Dff ? 12 : 8)) return false;
                const auto Type=Riff ? H.left(4) : H.right(4);
                const auto* P=H.data()+(Riff ? 4 : 0);
                qint64 N=Dff ? qFromBigEndian<quint64>(P) : Wave || Webp ? qFromLittleEndian<quint32>(P) : qFromBigEndian<quint32>(P);
                if (Riff || Png) {
                    const int Extra=Dff || Png ? 12 : 8;
                    if (N<0 || N>size_-At-Extra) return false;
                    if ((Png && Type!="tEXt" && Type!="iTXt") || (Riff && (Type=="data" || Type=="DSD " ||
                        Type=="SSND" || Type=="VP8 " || Type=="VP8L" || Type=="ALPH" || Type=="ICCP" || Type=="ANMF")))
                        if (!include(At,N+Extra)) return false;
                    At+=N+Extra+(Riff ? N%2 : 0);
                } else {
                    int Head=8;
                    if (N==1) {
                        const auto Wide=read(At+8,8);
                        if (Wide.size()!=8) return false;
                        N=qFromBigEndian<quint64>(Wide.data());
                        Head=16;
                    } else if (!N) N=size_-At;
                    if (N<Head || N>size_-At) return false;
                    if (Type=="mdat" && !include(At+Head,N-Head)) return false;
                    At+=N;
                }
            }
            return At==size_;
        }
        // HEIF keeps both coded images and Exif items inside mdat. Follow the
        // item directory and reject indirect/external extents we cannot prove.
        bool heif()
        {
            auto Find=[&](qint64 At,qint64 End,const QByteArray& Name) -> QByteArray {
                while (At<=End-8) {
                    const auto H=read(At,8);
                    if (H.size()!=8) return {};
                    const qint64 Size=qFromBigEndian<quint32>(H.data());
                    if (Size<8 || Size>End-At) return {};
                    if (H.mid(4)==Name) return read(At+8,Size-8);
                    At+=Size;
                }
                return {};
            };
            const auto Meta=Find(0,size_,"meta");
            if (Meta.size()<4) return false;
            QByteArray Locations,Info;
            for (qsizetype At=4; At<=Meta.size()-8;) {
                const auto N=qFromBigEndian<quint32>(Meta.data()+At);
                if (N<8 || N>Meta.size()-At) return false;
                const auto Kind=Meta.mid(At+4,4);
                if (Kind=="iloc") Locations=Meta.mid(At+8,N-8);
                if (Kind=="iinf") Info=Meta.mid(At+8,N-8);
                if (Kind=="iprp") {
                    const auto Properties=Meta.mid(At+8,N-8);
                    const auto Start=Properties.indexOf("ipco");
                    if (Start>=4) {
                        const qint64 Length=qFromBigEndian<quint32>(Properties.data()+Start-4);
                        if (Length<8 || Length>Properties.size()-Start+4) return false;
                        hash_.addData(QByteArrayView(Properties).sliced(Start-4,Length));
                    }
                }
                At+=N;
            }
            if (Info.size()<6 || Locations.size()<8 || uchar(Locations[0])>1) return false;
            QSet<int> Images;
            for (qsizetype At=Info[0] ? 8 : 6; At<=Info.size()-8;) {
                const auto N=qFromBigEndian<quint32>(Info.data()+At);
                if (N<20 || N>Info.size()-At || Info.mid(At+4,4)!="infe" || Info[At+8]!=2) return false;
                const auto Type=Info.mid(At+16,4);
                const bool Xmp=Type=="mime" && Info.mid(At+20,N-20).contains("application/rdf+xml");
                if (Type!="Exif" && !Xmp) Images.insert(qFromBigEndian<quint16>(Info.data()+At+12));
                At+=N;
            }
            const int Off=uchar(Locations[4])>>4, Length=Locations[4]&15, Base=uchar(Locations[5])>>4;
            if ((Locations[5]&15) || Off>8 || Length>8 || Base>8) return false;
            qsizetype At=6;
            bool Valid=true;
            auto Number=[&](int Width) -> quint64 {
                if (At>Locations.size()-Width) { Valid=false; return 0; }
                quint64 Value=0;
                while (Width--) Value=(Value<<8)+uchar(Locations[At++]);
                return Value;
            };
            const auto Count=Number(2);
            for (quint64 I=0; I<Count; ++I) {
                const auto Id=int(Number(2));
                if ((Locations[0] && Number(2)) || Number(2)) return false;
                const auto Start=Number(Base);
                const auto Parts=Number(2);
                if (!Valid || !Parts || Start>quint64(size_)) return false;
                const bool Image=Images.remove(Id);
                for (quint64 J=0; J<Parts; ++J) {
                    const auto Offset=Number(Off), N=Number(Length);
                    // ExifTool keeps zero-length Exif/XMP extents on explicit removal.
                    if (!Valid || Offset>quint64(size_)-Start || (Image && !N) || N>quint64(size_)-Start-Offset) return false;
                    if (Image && !include(Start+Offset,N)) return false;
                }
            }
            return Images.isEmpty() && At==Locations.size();
        }
        bool editPictures_=false;
        bool matroska()
        {
            qint64 At=0;
            auto Vint=[&](bool Id) -> qint64 {
                const auto H=read(At,1);
                if (H.isEmpty() || !H[0]) return -1;
                int Mask=128, N=1;
                while (!(H[0]&Mask)) { Mask>>=1; ++N; }
                const auto V=read(At,N);
                if (V.size()!=N || (Id && N>4)) return -1;
                At+=N;
                qint64 Value=uchar(V[0]) & (Id ? 255 : Mask-1);
                for (int I=1; I<N; ++I) Value=Value*256+uchar(V[I]);
                return Value;
            };
            bool Segment=false;
            while (At<size_) {
                auto Id=Vint(true);
                auto N=Vint(false);
                if (Id<0 || N<0 || N>size_-At) return false;
                if (Id==0x18538067 && !Segment) { Segment=true; continue; }
                if (editPictures_ && Id==0x1941a469) {
                    const auto End=At+N;
                    // Picture payloads are compared by the writer. Keep every
                    // other attachment in the hash, including embedded fonts.
                    while (At<End) {
                        const auto Child=Vint(true), Length=Vint(false);
                        if (Child<0 || Length<0 || Length>End-At) return false;
                        const auto Start=At, Next=At+Length;
                        bool Picture=false;
                        if (Child==0x61a7) {
                            while (At<Next) {
                                const auto Field=Vint(true), Bytes=Vint(false);
                                if (Field<0 || Bytes<0 || Bytes>Next-At) return false;
                                if (Field==0x4660 && Bytes<=128) Picture=read(At,Bytes).startsWith("image/");
                                At+=Bytes;
                            }
                            if (!Picture && !include(Start,Length)) return false;
                        } else if (Child!=0xec && Child!=0xbf) return false;
                        At=Next;
                    }
                    continue;
                }
                if ((Id==0x1f43b675 || Id==0x1941a469) && !include(At,N)) return false;
                At+=N;
            }
            return Segment;
        }
        bool tiff()
        {
            const auto H=read(0,8);
            if (H.size()!=8) return false;
            const bool Le=H.startsWith("II");
            auto U16=[Le](const char* P){ return Le ? qFromLittleEndian<quint16>(P) : qFromBigEndian<quint16>(P); };
            auto U32=[Le](const char* P){ return Le ? qFromLittleEndian<quint32>(P) : qFromBigEndian<quint32>(P); };
            qint64 At=U32(H.data()+4);
            for (int Page=0; At && Page<128; ++Page) {
                const auto Count=read(At,2);
                if (Count.size()!=2) return false;
                const int N=U16(Count.data());
                const auto Table=read(At+2,N*12+4);
                if (Table.size()!=N*12+4) return false;
                QList<quint32> Offsets,Lengths;
                for (int I=0; I<N; ++I) {
                    const auto* P=Table.data()+12*I;
                    int Id=U16(P);
                    if (Id==34675) {
                        if (!include(U32(P+8),U32(P+4))) return false;
                        continue;
                    }
                    if (Id!=273 && Id!=279 && Id!=324 && Id!=325) continue;
                    const int Width=U16(P+2)==3 ? 2 : U16(P+2)==4 ? 4 : 0;
                    const auto Entries=U32(P+4);
                    if (!Width || Entries>1048576) return false;
                    const auto Bytes=Entries*Width;
                    const auto Values=Bytes>4 ? read(U32(P+8),Bytes) : QByteArray(P+8,Bytes);
                    if (Values.size()!=Bytes) return false;
                    auto& List=(Id==273 || Id==324) ? Offsets : Lengths;
                    for (quint32 J=0; J<Bytes; J+=Width)
                        List.append(Width==2 ? U16(Values.data()+J) : U32(Values.data()+J));
                }
                if (Offsets.isEmpty() || Offsets.size()!=Lengths.size()) return false;
                for (int I=0; I<Offsets.size(); ++I)
                    if (!include(Offsets[I],Lengths[I])) return false;
                At=U32(Table.data()+12*N);
            }
            return !At;
        }

        HANDLE file_;
        qint64 size_;
        std::stop_token stop_;
        QCryptographicHash hash_{QCryptographicHash::Sha256};
        bool hashed_=false;
    };
}
