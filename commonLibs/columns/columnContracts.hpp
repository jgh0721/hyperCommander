#pragma once

#include <QDateTime>
#include <QLocale>
#include <QObject>
#include <QSet>
#include <QMap>
#include <QJsonValue>
#include <optional>
#include <QUuid>
#include <QVariant>
#include <QVector>
#include <array>
#include "columnTemplate.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagSchema.hpp"
#include <variant>
#include "commonLibs/view/columnWidthPolicy.hpp"

namespace hc::columns
{
    enum class FieldType { Text, Integer, UnsignedInteger, Real, Boolean, Date, Time, Timestamp };
    enum class ValueState { Ready, Empty, Pending, OnDemand, Unsupported, Error, Denied };
    enum class ProviderKind { BuiltIn, Wdx, DOpus, Lua, Tag };
    enum class EvaluationCost { Snapshot, Background, OnDemand };
    enum class LayoutMode { Details, NameFirst, NameLast };
    enum class SizeFormat { Bytes, Adaptive, KiB, MiB, GiB };
    using Payload = std::variant<QString, qint64, quint64, double, bool, QDate, QTime, QDateTime>;

    // Missing values never masquerade as zero, false, an empty string or an error label.
    // Raw integers remain exact; display formatting is a separate operation.
    class CellValue
    {
    public:
        static CellValue Ready(Payload Value)
        {
            if (const auto Real = std::get_if<double>(&Value); Real && !std::isfinite(*Real))
                return Missing(ValueState::Error, "non-finite number");
            CellValue Result;
            Result.state_ = ValueState::Ready;
            Result.value_ = std::move(Value);
            return Result;
        }
        static CellValue Missing(ValueState State, QString Error = {})
        {
            CellValue Result;
            Result.state_ = State == ValueState::Ready ? ValueState::Error : State;
            Result.error_ = std::move(Error);
            return Result;
        }
        CellValue WithDisplay(QString Text) const { auto Copy = *this; Copy.display_ = std::move(Text); return Copy; }
        const QString& Display() const { return display_; }
        ValueState State() const { return state_; }
        std::optional<FieldType> Type() const { return value_ ? std::optional(static_cast<FieldType>(value_->index())) : std::nullopt; }
        const std::optional<Payload>& Value() const { return value_; }
        const QString& Error() const { return error_; }
        QVariant Raw() const
        {
            return value_ ? std::visit([](const auto& Value) { return QVariant::fromValue(Value); }, *value_) : QVariant{};
        }
    private:
        ValueState state_ = ValueState::Empty;
        std::optional<Payload> value_;
        QString error_;
        QString display_;
    };

    // What a number counts. Drives condition editors (B/KiB/MiB/GiB, px) and never changes values.
    enum class FieldUnit { None, Bytes, Pixels, Count, Characters };
    struct FieldValueChoice { QString value_, title_; };
    struct FieldDefinition
    {
        QString id_; // Provider-qualified, case-sensitive: file.name, wdx.<plugin>.<field>, lua.<script>.<field>.
        QString title_;
        FieldType type_ = FieldType::Text;
        ProviderKind provider_ = ProviderKind::BuiltIn;
        EvaluationCost cost_ = EvaluationCost::Snapshot;
        bool sortable_ = true;
        Qt::Alignment defaultAlignment_ = {};
        // Picker grouping only; never part of identity. Built-in: a topic, plugin: its name, Lua: its script.
        QString group_;
        FieldUnit unit_ = FieldUnit::None;
        // A closed value set (raw value + label), e.g. Internet zones. Empty: free input.
        QVector<FieldValueChoice> choices_;
        bool descending_ = false;
    };
    struct FormatOptions
    {
        SizeFormat size_ = SizeFormat::Bytes;
        int precision_ = 2;
        QString datePattern_ = "yyyy-MM-dd HH:mm:ss";
        bool grouping_ = false, plusSign_ = false, utc_ = false, providerDisplay_ = true;
        bool operator==(const FormatOptions&) const = default;
    };
    enum class FirstOrder { Field, Ascending, Descending };
    struct ColumnDefinition
    {
        QUuid id_ = QUuid::createUuid(); // Instance identity, independent of title, field or visual/model position.
        QString fieldId_;
        QString template_; // Empty for a single field; compiled once when the profile changes.
        QString sortField_; // Empty uses the typed field, or the composed text for a template.
        QString title_;
        Qt::Alignment alignment_ = Qt::AlignLeft;
        FormatOptions format_;
        std::array<hc::view::ColumnWidthPolicy, 3> widths_;
        FirstOrder firstOrder_ = FirstOrder::Field;
        std::optional<QString> pendingValue_;
        bool operator==(const ColumnDefinition&) const = default;
    };
    struct SortDefinition
    {
        QUuid columnId_;
        Qt::SortOrder order_ = Qt::AscendingOrder;
        bool operator==(const SortDefinition&) const = default;
    };
    struct ScriptOutput {
        QString name_, title_;
        FieldType type_ = FieldType::Text;
        bool descending_ = false;
        bool operator==(const ScriptOutput&) const = default;
    };
    struct ScriptDefinition {
        QUuid id_ = QUuid::createUuid();
        QString title_, source_;
        QStringList dependencies_;
        QVector<ScriptOutput> outputs_;
        bool enabled_ = true;
        bool cacheFile_ = false;
        bool operator==(const ScriptDefinition&) const = default;
    };
    inline QString ScriptPrefix(const ScriptDefinition& Script) { return "lua." + Script.id_.toString(QUuid::Id128) + "."; }
    struct GroupingState
    {
        bool enabled_ = false;
        QUuid columnId_;
        QString mode_ = "value";
        Qt::SortOrder order_ = Qt::AscendingOrder;
        bool operator==(const GroupingState&) const = default;
    };
    struct ProfileGrouping
    {
        QVector<GroupingState> levels_;
        enum class Expand { All, None, First } expand_ = Expand::All;
        bool count_ = true, sizeTotal_ = false, latest_ = false;
        bool groupsHeader_ = false, hideGroupedColumn_ = false;
        // Preserve even non-object future/corrupt values without rejecting the column set.
        QJsonValue raw_ = QJsonValue::Undefined;
        bool operator==(const ProfileGrouping&) const = default;
    };
    struct ColumnProfile
    {
        QUuid id_ = QUuid::createUuid();
        QString title_;
        QUuid primaryNameId_;
        LayoutMode mode_ = LayoutMode::Details;
        // Opt-in presentation only: identity, editing and sort still use file.name.
        bool splitNameExtension_ = false;
        QVector<ColumnDefinition> columns_;
        QVector<SortDefinition> sorts_;
        QVector<ScriptDefinition> scripts_;
        std::optional<ProfileGrouping> grouping_;
        bool operator==(const ColumnProfile&) const = default;
    };
    inline QString DisplayField(const ColumnProfile& Profile, const ColumnDefinition& Column)
    {
        return Profile.splitNameExtension_ && Profile.mode_ == LayoutMode::Details &&
            Column.id_ == Profile.primaryNameId_ && Column.fieldId_ == "file.name"
            ? QStringLiteral("file.stem") : Column.fieldId_;
    }
    inline QString IdText(const QUuid& Id) { return Id.toString(QUuid::WithoutBraces); }
    inline QString ModeName(LayoutMode Mode)
    {
        switch (Mode) {
        case LayoutMode::Details: return "details";
        case LayoutMode::NameFirst: return "name-first";
        case LayoutMode::NameLast: return "name-last";
        }
        return {};
    }
    inline std::optional<LayoutMode> ParseMode(const QString& Name)
    {
        for (auto Mode : {LayoutMode::Details, LayoutMode::NameFirst, LayoutMode::NameLast})
            if (ModeName(Mode) == Name) return Mode;
        return {};
    }
    inline bool TagDescending(const QString& Id)
    {
        return Id == "tag.rating" || Id == "tag.year" || Id == "tag.photo.taken" || Id == "tag.duration"
            || Id == "tag.video.duration" || Id == "tag.bitrate" || Id == "tag.resolution" || Id == "tag.added"
            || Id == "tag.photo.width" || Id == "tag.photo.height" || Id == "tag.video.width" || Id == "tag.video.height";
    }

    inline QVector<FieldDefinition> TagFields()
    {
        QVector<FieldDefinition> Fields{
            {"tag.title", QObject::tr("제목"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("공통")},
            {"tag.comment", QObject::tr("설명"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("공통")},
            {"tag.copyright", QObject::tr("저작권"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("공통")},
            {"tag.rating", QObject::tr("평점"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("공통")},
            {"tag.keywords", QObject::tr("키워드"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("공통")},
            {"tag.resolution", QObject::tr("해상도"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("공통")},
            {"tag.album", QObject::tr("앨범"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.albumArtist", QObject::tr("앨범 아티스트"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.date", QObject::tr("날짜"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.composer", QObject::tr("작곡가"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.lyrics", QObject::tr("가사"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.mb.trackId", QObject::tr("MusicBrainz 트랙 ID"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.mb.releaseId", QObject::tr("MusicBrainz 발매 ID"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.track", QObject::tr("트랙"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.trackTotal", QObject::tr("전체 트랙"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.disc", QObject::tr("디스크"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.discTotal", QObject::tr("전체 디스크"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.year", QObject::tr("연도"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.bpm", QObject::tr("BPM"), FieldType::Real, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.replayGain.trackGain", QObject::tr("트랙 게인"), FieldType::Real, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.replayGain.albumGain", QObject::tr("앨범 게인"), FieldType::Real, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.replayGain.trackPeak", QObject::tr("트랙 피크"), FieldType::Real, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.replayGain.albumPeak", QObject::tr("앨범 피크"), FieldType::Real, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.artist", QObject::tr("아티스트"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.genre", QObject::tr("장르"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.duration", QObject::tr("재생 시간"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.bitrate", QObject::tr("비트레이트 (kbps)"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("음악")},
            {"tag.photo.camera", QObject::tr("카메라"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.lens", QObject::tr("렌즈"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.gps", QObject::tr("위치"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.iso", QObject::tr("ISO 감도"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.orientation", QObject::tr("방향"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.width", QObject::tr("너비"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.height", QObject::tr("높이"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.exposure", QObject::tr("노출 시간"), FieldType::Real, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.focal", QObject::tr("초점 거리"), FieldType::Real, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.photo.taken", QObject::tr("촬영 일시"), FieldType::Timestamp, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("사진")},
            {"tag.video.codec", QObject::tr("코덱"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.show", QObject::tr("프로그램"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.tmdbId", QObject::tr("TMDB ID"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.imdbId", QObject::tr("IMDb ID"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.duration", QObject::tr("재생 시간"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.width", QObject::tr("너비"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.height", QObject::tr("높이"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.season", QObject::tr("시즌"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.episode", QObject::tr("회차"), FieldType::Integer, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.audioTracks", QObject::tr("오디오 트랙"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
            {"tag.video.subtitles", QObject::tr("자막"), FieldType::Text, ProviderKind::Tag, EvaluationCost::Background, true, {}, QObject::tr("동영상")},
        };
        for (auto& Field : Fields) {
            Field.descending_ = TagDescending(Field.id_);
            if (Field.type_ == FieldType::Integer || Field.type_ == FieldType::Real) Field.defaultAlignment_ = Qt::AlignRight;
            if (Field.id_.endsWith(".width") || Field.id_.endsWith(".height")) Field.unit_ = FieldUnit::Pixels;
        }
        return Fields;
    }

    inline bool IsTagField(const QString& Id)
    {
        if (!Id.startsWith("tag.")) return false;
        if (Id.startsWith("tag.raw.")) return Id.size() <= meta::limits::DictionaryKeyBytes && tag::ParseRawId(Id).has_value();
        static const auto Known = [] {
            QSet<QString> Result;
            for (const auto& Field : TagFields()) Result.insert(Field.id_);
            return Result;
        }();
        return Known.contains(Id);
    }
    inline bool IsFieldId(const QString& Id)
    {
        if (Id.startsWith("tag.")) return IsTagField(Id);
        const auto Parts = Id.split('.');
        if (Parts.size() < 2) return false;
        if (Parts.front() != "file" && Parts.front() != "tag" && Parts.front() != "wdx" && Parts.front() != "wfx" && Parts.front() != "dopus" && Parts.front() != "dopusviewer" && Parts.front() != "dopusvfs" && Parts.front() != "lua") return false;
        if (Parts.front() != "file" && Parts.front() != "tag" && Parts.size() < 3) return false;
        for (const auto& Part : Parts) {
            if (Part.isEmpty()) return false;
            for (const auto Character : Part)
                if (!Character.isLetterOrNumber() && Character != '_' && Character != '-') return false;
        }
        return true;
    }
    inline const ScriptDefinition* FindScript(const ColumnProfile& Profile, const QString& Field) {
        for (const auto& Script : Profile.scripts_) for (const auto& Output : Script.outputs_)
            if (ScriptPrefix(Script) + Output.name_ == Field) return &Script;
        return nullptr;
    }
    inline QVector<FieldDefinition> ScriptFields(const ColumnProfile& Profile) {
        QVector<FieldDefinition> Result;
        for (const auto& Script : Profile.scripts_) for (const auto& Output : Script.outputs_)
            Result.append({ScriptPrefix(Script) + Output.name_, Script.title_ + " / " + Output.title_, Output.type_, ProviderKind::Lua, EvaluationCost::Background, true, {}, Script.title_, FieldUnit::None, {}, Output.descending_});
        return Result;
    }
    inline QString ValidateScripts(const ColumnProfile& Profile) {
        if (Profile.scripts_.size() > 32) return "script-count";
        QSet<QUuid> Ids; QMap<QUuid, int> Marks;
        for (const auto& Script : Profile.scripts_) {
            if (Script.id_.isNull() || Ids.contains(Script.id_) || Script.source_.toUtf8().size() > 65536 || Script.source_.contains(QChar(0)) ||
                Script.outputs_.isEmpty() || Script.outputs_.size() > 32 || Script.dependencies_.size() > 32) return "script-definition";
            Ids.insert(Script.id_); QSet<QString> Names;
            for (const auto& Output : Script.outputs_) {
                if (Output.name_.isEmpty() || Output.name_.size() > 64 || Names.contains(Output.name_) || int(Output.type_) < 0 || int(Output.type_) > int(FieldType::Timestamp)) return "script-output";
                for (const auto Ch : Output.name_) if (!Ch.isLetterOrNumber() && Ch != '_') return "script-output";
                Names.insert(Output.name_);
            }
            for (const auto& Dependency : Script.dependencies_) if (!IsFieldId(Dependency)) return "script-dependency";
        }
        std::function<bool(const ScriptDefinition&)> Visit = [&](const ScriptDefinition& Script) {
            if (Marks.value(Script.id_) == 1) return false;
            if (Marks.value(Script.id_) == 2) return true;
            Marks[Script.id_] = 1;
            for (const auto& Dependency : Script.dependencies_) if (Dependency.startsWith("lua.")) {
                const auto* Other = FindScript(Profile, Dependency); if (!Other || !Visit(*Other)) return false;
            }
            Marks[Script.id_] = 2; return true;
        };
        for (const auto& Script : Profile.scripts_) if (!Visit(Script)) return "script-cycle-or-missing-dependency";
        return {};
    }
    inline QString Validate(const ColumnProfile& Profile)
    {
        if (Profile.id_.isNull() || Profile.columns_.isEmpty() || ModeName(Profile.mode_).isEmpty()) return "profile";
        if (const auto Error = ValidateScripts(Profile); !Error.isEmpty()) return Error;
        QSet<QUuid> Ids;
        bool PrimaryFound = false;
        for (const auto& Column : Profile.columns_) {
            if (Column.id_.isNull() || Ids.contains(Column.id_)) return "column-id";
            Ids.insert(Column.id_);
            if (Column.template_.isEmpty() && !IsFieldId(Column.fieldId_)) return "field-id";
            if (Column.firstOrder_ < FirstOrder::Field || Column.firstOrder_ > FirstOrder::Descending) return "first-order";
            if (Column.pendingValue_ && (Column.pendingValue_->size() > 4096 || Column.pendingValue_->contains(QChar(0)))) return "pending-value";
            if (!CompileTemplate(Column.template_).Valid()) return "template";
            if (!Column.sortField_.isEmpty() && !IsFieldId(Column.sortField_)) return "sort-field";
            if (Column.alignment_ != Qt::AlignLeft && Column.alignment_ != Qt::AlignRight && Column.alignment_ != Qt::AlignCenter) return "alignment";
            if (Column.format_.precision_ < 0 || Column.format_.precision_ > 6 || Column.format_.datePattern_.isEmpty() ||
                int(Column.format_.size_) < 0 || int(Column.format_.size_) > int(SizeFormat::GiB)) return "format";
            for (const auto& Width : Column.widths_) if (!hc::view::Validate(Width).empty()) return "width";
            if (Column.id_ == Profile.primaryNameId_) {
                if (!Column.template_.isEmpty()) return "primary-field";
                if (Column.fieldId_ != "file.name" && Column.fieldId_ != "file.stem") return "primary-field";
                if (Column.widths_[1].hidden_ || Column.widths_[2].hidden_) return "primary-hidden";
                PrimaryFound = true;
            }
        }
        if (!PrimaryFound) return "primary-id";
        for (int Mode = 0; Mode < 3; ++Mode) {
            bool Visible = false;
            for (const auto& Column : Profile.columns_) Visible |= !Column.widths_[Mode].hidden_;
            if (!Visible) return "no-visible-column";
        }
        QSet<QUuid> Sorted;
        for (const auto& Sort : Profile.sorts_) {
            if (!Ids.contains(Sort.columnId_) || Sorted.contains(Sort.columnId_) ||
                (Sort.order_ != Qt::AscendingOrder && Sort.order_ != Qt::DescendingOrder)) return "sort";
            Sorted.insert(Sort.columnId_);
        }
        return {};
    }

    inline QString Format(const CellValue& Value, const FormatOptions& Options = {})
    {
        if (Value.State() != ValueState::Ready) return {};
        if (Options.providerDisplay_ && !Value.Display().isEmpty()) return Value.Display();
        const auto Raw = Value.Raw();
        if (Raw.metaType() == QMetaType::fromType<QDateTime>()) return (Options.utc_ ? Raw.toDateTime().toUTC() : Raw.toDateTime().toLocalTime()).toString(Options.datePattern_);
        if (Raw.metaType() == QMetaType::fromType<QDate>()) return Raw.toDate().toString(Options.datePattern_ == "yyyy-MM-dd HH:mm:ss" ? "yyyy-MM-dd" : Options.datePattern_);
        if (Raw.metaType() == QMetaType::fromType<QTime>()) return Raw.toTime().toString(Options.datePattern_ == "yyyy-MM-dd HH:mm:ss" ? "HH:mm:ss" : Options.datePattern_);
        QLocale Locale; if (!Options.grouping_) Locale.setNumberOptions(Locale.numberOptions() | QLocale::OmitGroupSeparator);
        if (Raw.metaType() == QMetaType::fromType<quint64>() && Options.size_ != SizeFormat::Bytes) {
            auto Number = static_cast<double>(Raw.toULongLong());
            int Unit = Options.size_ == SizeFormat::Adaptive ? 0 : int(Options.size_) - 1;
            if (Options.size_ == SizeFormat::Adaptive) {
                while (Number >= 1024 && Unit < 6) { Number /= 1024; ++Unit; }
            } else for (int Index = 0; Index < Unit; ++Index) Number /= 1024;
            const QStringList Units{"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
            return (Options.plusSign_ ? Locale.positiveSign() : QString{}) + Locale.toString(Number, 'f', Options.precision_) + ' ' + Units[Unit];
        }
        QString Number;
        if (*Value.Type() == FieldType::Integer) Number = Locale.toString(Raw.toLongLong());
        else if (*Value.Type() == FieldType::UnsignedInteger) Number = Locale.toString(Raw.toULongLong());
        else if (*Value.Type() == FieldType::Real) Number = Locale.toString(Raw.toDouble(), 'f', Options.precision_);
        if (!Number.isEmpty()) {
            if (Options.plusSign_ && !Number.startsWith(Locale.negativeSign())) Number.prepend(Locale.positiveSign());
            return Number;
        }
        return Raw.toString();
    }
    inline CellValue RenderTemplate(const CompiledTemplate& Template, const FormatOptions& Options, const std::function<CellValue(const QString&)>& Read)
    {
        if (!Template.Valid()) return CellValue::Missing(ValueState::Error, Template.error_);
        QString Text; std::optional<CellValue> Failure;
        for (const auto& Part : Template.parts_) {
            if (!Part.field_) Text += Part.text_;
            else {
                const auto Value = Read(Part.text_);
                if (Value.State() != ValueState::Ready && Value.State() != ValueState::Empty) {
                    // A later missing dependency must not hide an unfinished query.
                    if (!Failure || Value.State() == ValueState::Pending || Failure->State() != ValueState::Pending) Failure = Value;
                }
                else Text += Format(Value, Options);
            }
            if (Text.size() > 65536) return CellValue::Missing(ValueState::Error, "template-result-budget");
        }
        return Failure.value_or(CellValue::Ready(Text));
    }

}
