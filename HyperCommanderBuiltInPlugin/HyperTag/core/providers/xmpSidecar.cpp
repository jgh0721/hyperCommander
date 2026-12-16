#include "stdafx.h"
#include "providers.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <QXmlStreamReader>
#include <QIODevice>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    static bool parse(QXmlStreamReader& Xml, Fields& Out)
    {
        Xml.setEntityExpansionLimit(1024);
        const auto Key = [](QStringView Uri, QStringView Name) -> QString {
            if (Uri == u"http://purl.org/dc/elements/1.1/") {
                if (Name == u"title") return "tag.title";
                if (Name == u"description") return "tag.comment";
                if (Name == u"creator") return "tag.artist";
                if (Name == u"subject") return "tag.keywords";
                if (Name == u"rights") return "tag.copyright";
                if (Name == u"date") return "tag.date";
            }
            if (Uri == u"http://ns.adobe.com/xap/1.0/") {
                if (Name == u"Rating") return "tag.rating";
                if (Name == u"CreateDate") return "tag.photo.taken";
            }
            if (Uri==u"http://ns.adobe.com/tiff/1.0/") {
                if (Name==u"Model") return "tag.photo.camera";
                if (Name==u"Orientation") return "tag.photo.orientation";
            }
            if (Uri==u"http://ns.adobe.com/exif/1.0/aux/" && Name==u"Lens") return "tag.photo.lens";
            if (Uri == u"http://ns.adobe.com/exif/1.0/") {
                if (Name==u"ExposureTime") return "tag.photo.exposure";
                if (Name==u"FocalLength") return "tag.photo.focal";
                if (Name==u"ISOSpeedRatings") return "tag.photo.iso";
                if (Name == u"DateTimeOriginal") return "tag.photo.taken";
                if (Name == u"GPSLatitude" || Name == u"GPSLongitude") return Name.toString();
            }
            return {};
        };
        QString Lat, Lon;
        const auto Save = [&](const QString& Id, const QString& Value) {
            if (Id.isEmpty() || Value.isEmpty()) return;
            static const QHash<QString,QString> TextKeys{{"tag.title","dc:title"},{"tag.comment","dc:description"},
                {"tag.artist","dc:creator"},{"tag.copyright","dc:rights"},{"tag.keywords","dc:subject"},{"tag.rating","xmp:Rating"}};
            if (TextKeys.contains(Id)) Out.Raw("xmp",TextKeys.value(Id),Value);
            if (Id == "GPSLatitude") Lat = Value;
            else if (Id == "GPSLongitude") Lon = Value;
            else if (Id=="tag.photo.iso" || Id=="tag.photo.orientation") {
                bool Ok=false;
                const auto N=Value.toLongLong(&Ok);
                if (Ok && N>0) Out.Add(Id,{N});
            } else if (Id=="tag.photo.focal" || Id=="tag.photo.exposure") {
                const auto Parts=Value.split('/');
                const auto D=Parts.size()==1 ? 1.0 : Parts.value(1).toDouble();
                if (D>0 && Parts.value(0).toDouble()>0) Out.Add(Id,{Parts.value(0).toDouble()/D});
            } else if (Id == "tag.rating") {
                bool Ok = false;
                const auto N = Value.toLongLong(&Ok);
                if (Ok && N >= 0 && N <= 5) Out.Add(Id, {N});
            } else if (Id == "tag.photo.taken") {
                const auto Date = QDateTime::fromString(Value,Qt::ISODate);
                if (Date.isValid()) Out.Add(Id,{Date});
            } else Out.Text(Id,Value,Id == "tag.artist" || Id == "tag.keywords");
        };
        QStringList Stack, Values;
        bool Rdf = false;
        while (!Xml.atEnd()) {
            Xml.readNext();
            if (Xml.isDTD() || Xml.isEntityReference()) return false;
            if (Xml.isStartElement()) {
                if (Stack.size() >= 64) return false;
                auto Id = Key(Xml.namespaceUri(),Xml.name());
                if (Xml.namespaceUri() == u"http://www.w3.org/1999/02/22-rdf-syntax-ns#") {
                    if (Xml.name() == u"RDF") Rdf = true;
                    if (!Stack.isEmpty() && (Xml.name() == u"li" || Xml.name() == u"Seq" || Xml.name() == u"Alt" || Xml.name() == u"Bag"))
                        Id = Stack.last();
                }
                Stack.append(Id);
                Values.append(QString());
                for (const auto& A : Xml.attributes()) Save(Key(A.namespaceUri(),A.name()),A.value().toString());
            } else if (Xml.isCharacters() && !Stack.isEmpty()) Values.last() += Xml.text();
            else if (Xml.isEndElement() && !Stack.isEmpty()) Save(Stack.takeLast(),Values.takeLast().trimmed());
        }
        const auto Coordinate=[](const QString& Value) {
            if (!Value.contains(',')) return Value;
            const auto Parts=Value.chopped(1).split(',');
            auto N=Parts.value(0).toDouble()+Parts.value(1).toDouble()/60+Parts.value(2).toDouble()/3600;
            if (Value.endsWith('S') || Value.endsWith('W')) N=-N;
            return QString::number(N,'g',12);
        };
        if (!Lat.isEmpty() && !Lon.isEmpty()) Out.Text("tag.photo.gps",Coordinate(Lat)+","+Coordinate(Lon));
        return Rdf && !Xml.hasError();
    }

    bool Xmp(const QByteArray& Data, Fields& Out)
    {
        Fields Parsed;
        QXmlStreamReader Xml(Data);
        if (!parse(Xml,Parsed)) return false;
        for (auto It = Parsed.values_.cbegin(); It != Parsed.values_.cend(); ++It) {
            if (Out.values_.contains(It.key())) continue;
            const int Count = int(It.value().toArray().size());
            if (Count > meta::limits::Fields-Out.count_) { Out.truncated_ = true; break; }
            Out.values_[It.key()] = It.value();
            Out.count_ += Count;
        }
        Out.truncated_ |= Parsed.truncated_;
        return true;
    }

    bool XmpSidecar(Input& Source, const QString&, Fields& Out)
    {
        class XmlDevice final : public QIODevice {
        public:
            explicit XmlDevice(Input& File) : source_(File) { open(QIODevice::ReadOnly); }
            qint64 size() const override { return source_.Size(); }
        private:
            qint64 readData(char* Buffer,qint64 Count) override { return source_.ReadAt(pos(),Buffer,Count); }
            qint64 writeData(const char*,qint64) override { return -1; }
            Input& source_;
        };
        if (Source.Size() > 2*1024*1024) { Source.Fail(HC_TAG_LIMIT); return false; }
        XmlDevice Device(Source);
        QXmlStreamReader Xml(&Device);
        return parse(Xml,Out);
    }
}
