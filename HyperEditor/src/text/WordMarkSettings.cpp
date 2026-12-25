#include "stdafx.h"
#include "text/WordMarkSettings.h"

/// 모듈

/// UIs

/// 기타 헤더파일
#include "core/AppSettings.h"
#include "text/ScintillaQtDirectBackend.h"

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Edit.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>
#include <fmwidgets/MarkBar.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace
{
    using Shape = WordMarkSettings::Shape;
    const QString Prefix = QStringLiteral("textView/wordMarks/");
    const QStringList ShapeNames{QStringLiteral("both"), QStringLiteral("fill"), QStringLiteral("frame"), QStringLiteral("underline")};

    // A stored value of the wrong type counts as missing.
    QVariant valueOf(const QJsonObject& Data, const QString& Section, const QString& Key)
    {
        const auto Default = hc::defaults::edit::ViewValue(Prefix + Section + QLatin1Char('/') + Key);
        const auto Stored = Data[Section].toObject().value(Key);
        return (Default.typeId() == QMetaType::Bool ? Stored.isBool() : Stored.isString()) ? Stored.toVariant() : Default;
    }
    Shape shapeOf(const QJsonObject& Data, const QString& Section)
    {
        const auto Index = ShapeNames.indexOf(valueOf(Data, Section, QStringLiteral("shape")).toString());
        return Shape(qMax<qsizetype>(0, Index));
    }
}

WordMarkSettings WordMarkSettings::FromJson(const QJsonObject& Data)
{
    const QString Same = QStringLiteral("occurrence"), Marks = QStringLiteral("marks");
    const auto On = [&Data](const QString& Section, const char* Key) { return valueOf(Data, Section, QLatin1String(Key)).toBool(); };
    WordMarkSettings Result;
    Result.occurrence_ = On(Same, "enabled");
    Result.selectionOnly_ = On(Same, "selectionOnly");
    Result.occurrenceShape_ = shapeOf(Data, Same);
    Result.occurrenceCase_ = On(Same, "case");
    Result.occurrenceWord_ = On(Same, "word");
    Result.occurrenceMap_ = On(Same, "minimap");
    Result.occurrenceColor_ = QColor::fromString(valueOf(Data, Same, QStringLiteral("color")).toString());
    Result.markShape_ = shapeOf(Data, Marks);
    Result.markCase_ = On(Marks, "case");
    Result.markWord_ = On(Marks, "word");
    Result.markMap_ = On(Marks, "minimap");
    Result.markBar_ = On(Marks, "bar");
    for (int Slot = 0; Slot < SlotCount; ++Slot) {
        const QString Key = QStringLiteral("color%1").arg(Slot + 1);
        Result.colors_[Slot] = QColor::fromString(valueOf(Data, Marks, Key).toString());
        if (!Result.colors_[Slot].isValid())
            Result.colors_[Slot] = QColor::fromString(hc::defaults::edit::ViewValue(Prefix + Marks + QLatin1Char('/') + Key).toString());
    }
    return Result;
}

QJsonObject WordMarkSettings::ToJson() const
{
    QJsonObject Marks{{"shape", ShapeNames[int(markShape_)]}, {"case", markCase_}, {"word", markWord_}, {"minimap", markMap_}, {"bar", markBar_}};
    for (int Slot = 0; Slot < SlotCount; ++Slot)
        Marks[QStringLiteral("color%1").arg(Slot + 1)] = colors_[Slot].name(QColor::HexRgb).toUpper();
    return {{"occurrence", QJsonObject{{"enabled", occurrence_}, {"selectionOnly", selectionOnly_}, {"shape", ShapeNames[int(occurrenceShape_)]},
                {"case", occurrenceCase_}, {"word", occurrenceWord_}, {"minimap", occurrenceMap_},
                {"color", occurrenceColor_.isValid() ? occurrenceColor_.name(QColor::HexRgb).toUpper() : QString()}}},
            {"marks", Marks}};
}

WordMarkSettings WordMarkSettings::Load()
{
    return FromJson(AppSettings().value(QStringLiteral("textView")).toJsonObject()[QStringLiteral("wordMarks")].toObject());
}

void WordMarkSettings::StoreOccurrenceEnabled(bool On)
{
    {
        AppSettings Stored;
        Stored.setValue(Prefix + QStringLiteral("occurrence/enabled"), On);
    } // AppSettings writes on destruction, before anyone reloads.
    WordMarkSettingsNotifier::Instance().Notify();
}

QColor WordMarkSettings::OccurrenceInk(bool Dark) const
{
    return occurrenceColor_.isValid() ? occurrenceColor_ : Dark ? QColor(0xB9, 0xB8, 0xAC) : QColor(0x6B, 0x6A, 0x5E);
}

void WordMarkSettings::Apply(ScintillaQtDirectBackend& Editor, bool Dark) const
{
    const auto Configure = [&Editor](int Id, Shape Mode, QColor Ink, int Fill, int Line) {
        const bool Filled = Mode == Shape::Both || Mode == Shape::Fill;
        const bool Lined = Mode == Shape::Both || Mode == Shape::Frame;
        const bool Under = Mode == Shape::Underline;
        Ink.setAlpha(Filled ? Fill : 0);
        Editor.setIndicatorStyle(Id, Under ? INDIC_PLAIN : INDIC_STRAIGHTBOX, Ink);
        Editor.Send(SCI_INDICSETOUTLINEALPHA, quintptr(Id), Lined ? Line : Under ? 255 : 0);
        Editor.Send(SCI_INDICSETSTROKEWIDTH, quintptr(Id), Under ? 200 : 100);
    };
    for (int Slot = 0; Slot < SlotCount; ++Slot)
        Configure(MarkIndicator + Slot, markShape_, colors_[Slot], fm::ui::MarkBar::fillAlpha(Dark), 210);
    Configure(OccurrenceIndicator, occurrenceShape_, OccurrenceInk(Dark), Dark ? 62 : 44, Dark ? 150 : 135);
}

WordMarkSettingsNotifier& WordMarkSettingsNotifier::Instance()
{
    static WordMarkSettingsNotifier Notifier;
    return Notifier;
}
