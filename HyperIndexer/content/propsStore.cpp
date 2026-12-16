#include "stdafx.h"
#include "propsStore.hpp"

/// 모듈
#include "HyperCommanderBuiltInPlugin/HyperTag/core/providerRegistry.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagSchema.hpp"
#include "commonLibs/meta/metaJson.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include <ShlObj.h>
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <lz4.h>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::index::content
{
    namespace props
    {
        namespace
        {
            const QMap<QString, meta::Type>& allowed()
            {
                // 명시적으로 승인한 정규 키만. tag.raw.*, GPS, 바이너리, 공급자가 추가한 키는 기본 거부.
                static const auto Keys = [] {
                    const auto Names = QStringLiteral(
                        "title album albumArtist artist composer genre date year copyright track trackTotal disc discTotal "
                        "bpm duration bitrate keywords rating mb.trackId mb.releaseId replayGain.trackGain replayGain.albumGain "
                        "replayGain.trackPeak replayGain.albumPeak photo.camera photo.lens photo.taken photo.iso photo.orientation "
                        "photo.width photo.height photo.exposure photo.focal video.codec video.show video.tmdbId video.imdbId "
                        "video.duration video.width video.height video.season video.episode video.audioTracks video.subtitles").split(' ');
                    QMap<QString, meta::Type> Result;
                    for (const auto& Item : tag::Schema) {
                        const auto Key = QString::fromLatin1(Item.id_.data(), Item.id_.size());
                        if (Names.contains(Key.sliced(4))) Result.insert(Key, Item.type_);
                    }
                    return Result;
                }();
                return Keys;
            }

            template<typename T>
            T row(QByteArrayView Bytes, qsizetype At = 0)
            {
                T Value;
                std::memcpy(&Value, Bytes.data() + At, sizeof(T));
                return Value;
            }

            Entry entry(QByteArrayView Bytes, quint64 Index)
            {
                return row<Entry>(Bytes, sizeof(Header) + Index * sizeof(Entry));
            }

            struct Block { QByteArrayView packed_; quint32 raw_; };

            bool writeBlocks(QIODevice& Output, const QMap<FileKey, Block>& Blocks, const std::atomic_bool* Cancel)
            {
                Header Head;
                Head.count_ = Blocks.size();
                const auto Put = [&](const auto& Item) {
                    return (!Cancel || !*Cancel) && Output.write(reinterpret_cast<const char*>(&Item), sizeof(Item)) == sizeof(Item);
                };
                if (!Put(Head)) return false;
                quint64 Offset = sizeof(Head) + sizeof(Entry) * Head.count_;
                for (auto It = Blocks.cbegin(); It != Blocks.cend(); ++It) {
                    const auto Size = quint32(It->packed_.size());
                    if (!Put(Entry{It.key(), Offset, Size, It->raw_})) return false;
                    Offset += Size;
                }
                for (const auto& Item : Blocks) {
                    if (Cancel && *Cancel) return false;
                    if (Item.raw_ && Output.write(Item.packed_.data(), Item.packed_.size()) != Item.packed_.size()) return false;
                }
                return true;
            }
        }

        std::optional<Record> Project(const meta::FileKey& File, const QJsonObject& Reply)
        {
            if (Reply["protocol"].toInt() != meta::Protocol || !Reply["fields"].isObject() ||
                Reply["next"].toInt(0) != -1 || !Reply["truncated"].isBool()) return {};
            Record Result;
            Result.file_ = File;
            Result.file_.path_.clear();
            Result.truncated_ = Reply["truncated"].toBool();
            for (const auto& Provider : Reply["providers"].toArray()) {
                const auto Id = Provider.toString();
                for (const auto& Info : {tag::Audio, tag::Wic, tag::Heif, tag::Raw, tag::XmpReader, tag::Tiny, tag::Video})
                    if (Id == Info.id_) Result.providers_.insert(Id, Info.version_);
                if (!Result.providers_.contains(Id)) return {};
            }
            if (Result.providers_.isEmpty()) return {};
            const auto Fields = Reply["fields"].toObject();
            for (auto It = allowed().cbegin(); It != allowed().cend(); ++It) {
                if (!Fields.contains(It.key())) continue;
                const auto Values = Fields[It.key()].toArray();
                if (Values.isEmpty() || Values.size() > meta::limits::Fields) return {};
                for (const auto& Value : Values) {
                    auto Parsed = meta::ParseValue(Value.toObject());
                    if (!Parsed || Parsed->value_.index() != size_t(It.value())) return {};
                    Result.fields_[It.key()].append(std::move(*Parsed));
                }
            }
            return Result;
        }

        bool Stored(const QString& Field) { return allowed().contains(Field); }

        QByteArray Encode(const Record& Item)
        {
            if (Item.file_.fileId_.size() != 16 || Item.file_.rev_.size_ < 0 || Item.providers_.isEmpty()) return {};
            QJsonObject Fields, Providers;
            for (auto It = Item.providers_.cbegin(); It != Item.providers_.cend(); ++It) Providers.insert(It.key(), It.value());
            for (auto It = Item.fields_.cbegin(); It != Item.fields_.cend(); ++It) {
                const auto Type = allowed().constFind(It.key());
                if (Type == allowed().cend()) return {};
                QJsonArray Values;
                for (const auto& V : It.value()) {
                    if (V.value_.index() != size_t(*Type)) return {};
                    Values.append(meta::ValueJson(V));
                }
                Fields.insert(It.key(), Values);
            }
            auto Key = meta::FileJson(Item.file_);
            Key.remove("path");
            const auto Bytes = QJsonDocument(QJsonObject{{"file", Key}, {"providers", Providers}, {"fields", Fields},
                {"truncated", Item.truncated_}}).toJson(QJsonDocument::Compact);
            return Bytes.size() <= MaxRecord ? Bytes : QByteArray{};
        }

        std::optional<Record> Decode(QByteArrayView Bytes)
        {
            if (Bytes.isEmpty() || Bytes.size() > MaxRecord) return {};
            auto Json = QJsonDocument::fromJson(Bytes.toByteArray()).object();
            const auto Key = Json.take("file").toObject();
            const auto Versions = Json.take("providers").toObject();
            const auto Source = meta::IdSource(Key["source"].toInt(-1));
            if (Source != meta::IdSource::Ntfs128 && Source != meta::IdSource::Refs128) return {};
            meta::FileKey File{QUuid(Key["volume"].toString()), Key["serial"].toString().toULongLong(),
                QByteArray::fromHex(Key["id"].toString().toLatin1()), Source, {}, meta::ParseRevision(Key["revision"].toObject())};
            Json["providers"] = QJsonArray::fromStringList(Versions.keys());
            Json["protocol"] = meta::Protocol;
            Json["next"] = -1;
            auto Result = Project(File, Json);
            if (!Result || Encode(*Result) != Bytes) return {};
            return Result;
        }

        bool Validate(QByteArrayView Section)
        {
            if (Section.size() < sizeof(Header)) return false;
            const auto Head = row<Header>(Section);
            const auto Size = quint64(Section.size());
            if (Head.magic_ != Header{}.magic_ || Head.version_ != Version || Head.count_ > (Size - sizeof(Header)) / sizeof(Entry))
                return false;
            auto Offset = sizeof(Header) + Head.count_ * sizeof(Entry);
            FileKey Last{};
            for (quint64 I = 0; I < Head.count_; ++I) {
                const auto Item = entry(Section, I);
                if ((I && Item.key_ <= Last) || Item.offset_ != Offset || Item.packed_ > Size - Offset ||
                    Item.raw_ > MaxRecord || bool(Item.raw_) != bool(Item.packed_) ||
                    Item.packed_ > quint32(LZ4_compressBound(int(Item.raw_)))) return false;
                Last = Item.key_;
                Offset += Item.packed_;
            }
            return Offset == Size;
        }

        // 판독기가 목차를 검증한 불변 구역에서만 부른다. 빈 값은 삭제, nullopt는 키 없음.
        std::optional<QByteArray> Lookup(QByteArrayView Section, FileKey Key)
        {
            if (Section.size() < sizeof(Header)) return {};
            quint64 Begin = 0, End = row<Header>(Section).count_;
            if (End > (Section.size() - sizeof(Header)) / sizeof(Entry)) return {};
            while (Begin < End) {
                const auto Mid = Begin + (End - Begin) / 2;
                const auto Item = entry(Section, Mid);
                if (Item.key_ < Key) Begin = Mid + 1;
                else if (Item.key_ > Key) End = Mid;
                else {
                    if (!Item.raw_ || Item.raw_ > MaxRecord || Item.offset_ > quint64(Section.size()) ||
                        Item.packed_ > quint64(Section.size()) - Item.offset_ || Item.packed_ > INT_MAX) return QByteArray{};
                    QByteArray Data(Item.raw_, Qt::Uninitialized);
                    if (LZ4_decompress_safe(Section.data() + Item.offset_, Data.data(), int(Item.packed_), int(Item.raw_)) != int(Item.raw_))
                        return QByteArray{};
                    return Data;
                }
            }
            return {};
        }

        bool Write(QIODevice& Output, const QMap<FileKey, QByteArray>& Rows)
        {
            QMap<FileKey, Block> Blocks;
            QList<QByteArray> Storage;
            for (auto It = Rows.cbegin(); It != Rows.cend(); ++It) {
                if (It->isEmpty()) { Blocks.insert(It.key(), Block{}); continue; }
                if (It->size() > MaxRecord) return false;
                const auto Size = int(It->size());
                QByteArray Data(LZ4_compressBound(Size), Qt::Uninitialized);
                const auto N = LZ4_compress_default(It->data(), Data.data(), Size, int(Data.size()));
                if (N <= 0) return false;
                Data.resize(N);
                Storage.append(std::move(Data));
                Blocks.insert(It.key(), Block{Storage.last(), quint32(Size)});
            }
            return writeBlocks(Output, Blocks, nullptr);
        }

        bool Merge(QIODevice& Output, std::span<const QByteArrayView> OldestFirst, bool Base, const std::atomic_bool* Cancel)
        {
            // 부분 병합은 삭제도 다음 세대로 전달한다. 전체 병합에서만 지우며 압축 데이터는 다시 풀지 않는다.
            QMap<FileKey, Block> Latest;
            for (auto Section : OldestFirst) {
                if (!Validate(Section)) return false;
                const auto Count = row<Header>(Section).count_;
                for (quint64 I = 0; I < Count; ++I) {
                    if (Cancel && *Cancel) return false;
                    const auto Item = entry(Section, I);
                    if (Base && !Item.raw_) Latest.remove(Item.key_);
                    else Latest.insert(Item.key_, Block{Section.sliced(Item.offset_, Item.packed_), Item.raw_});
                }
            }
            return writeBlocks(Output, Latest, Cancel);
        }
    }
}
