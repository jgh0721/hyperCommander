#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class ScintillaQtDirectBackend;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <array>

// Same-word highlighting and the five colour marks, stored under textView/wordMarks/ in the documentViews section.
// Defaults live in hc::defaults::edit::ViewValues(); a missing or invalid value falls back to them one by one.
struct WordMarkSettings
{
    enum class Shape { Both, Fill, Frame, Underline };
    static constexpr int SlotCount = 5;
    // Free Scintilla indicators. Find uses 14–17 and 20–23, braces 24–25, EPUB and reST diagnostics 26–30.
    static constexpr int MarkIndicator = 8;
    static constexpr int OccurrenceIndicator = MarkIndicator + SlotCount;

    // 같은 단어 강조
    bool occurrence_ = true;
    bool selectionOnly_ = false;
    Shape occurrenceShape_ = Shape::Both;
    bool occurrenceCase_ = true;
    bool occurrenceWord_ = true;
    bool occurrenceMap_ = true;
    QColor occurrenceColor_; // invalid: the theme's grey
    // 색 표시
    Shape markShape_ = Shape::Both;
    bool markCase_ = true;
    bool markWord_ = false;
    bool markMap_ = true;
    bool markBar_ = true;
    std::array<QColor, SlotCount> colors_;

    bool operator==(const WordMarkSettings&) const = default;

    // The textView/wordMarks object.
    static WordMarkSettings FromJson(const QJsonObject& Data);
    QJsonObject ToJson() const;
    static WordMarkSettings Load();
    // Writes this one value and tells every open editor.
    static void StoreOccurrenceEnabled(bool On);

    QColor OccurrenceInk(bool Dark) const;
    // Defines the six indicators of one editor.
    void Apply(ScintillaQtDirectBackend& Editor, bool Dark) const;
};

// One notifier per process, like TextMinimapSettingsNotifier: a toggle in one editor reaches every editor at once.
class WordMarkSettingsNotifier final : public QObject
{
    Q_OBJECT

public:
    static WordMarkSettingsNotifier& Instance();
    void Notify() { emit Changed(); }

signals:
    void Changed();
};
