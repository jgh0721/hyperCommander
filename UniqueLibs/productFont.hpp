#pragma once
#include "productDefaults.hpp"
#include <QFont>
#include <optional>

namespace hc::theme
{
    // 앱 기본 글꼴부터 다시 계산해야 설정을 반복 적용해도 배율이 누적되지 않는다.
    inline QFont ScaledDialogFont(qreal Scale)
    {
        QFont Font;
        const qreal Points = Font.pointSizeF() > 0 ? Font.pointSizeF() : Font.pixelSize() * 0.75;
        Font.setPointSizeF(Points * Scale);
        return Font;
    }

    inline int DisplayFontPx(const QFont& Font)
    {
        return qRound(Font.pointSizeF() / 0.75);
    }

    inline QFont DisplayFont(const QJsonObject& Fonts, const QString& Role)
    {
        const auto Record = Fonts[Role].toObject();
        const auto Default = hc::defaults::FontDefaults(Role);
        const auto Family = Record["family"].toString(Default["family"].toString());
        const int Size = hc::defaults::ReadFontPx(Record, Role);
        const bool Invalid = !Size && (Record.contains("pixelSize") || Record.contains("pointSize"));
        QFont Font(Family);
        Font.setPointSizeF((Size ? Size : hc::defaults::FontDefaults(Role, Invalid)["pixelSize"].toInt()) * 0.75);
        Font.setStyleStrategy(QFont::PreferAntialias);
        Font.setHintingPreference(QFont::PreferFullHinting);
        return Font;
    }

    // 직접 지정 영역(fonts.<영역>)은 범위를 넘지 않게 맞춘 크기로 만든다.
    inline QFont AreaFont(const QJsonObject& Fonts, const QString& Key)
    {
        const auto Record = Fonts[Key].toObject();
        QFont Font(Record["family"].toString(hc::defaults::FontDefaults(Key)["family"].toString()));
        Font.setPointSizeF(hc::defaults::ClampedFontPx(Record, Key) * 0.75);
        Font.setStyleStrategy(QFont::PreferAntialias);
        Font.setHintingPreference(QFont::PreferFullHinting);
        return Font;
    }

    // 실제 패널과 초안 미리보기가 같은 기준으로 계산한다.
    struct AreaFonts
    {
        explicit AreaFonts(const QJsonObject& Source)
        {
            const auto Fonts = hc::defaults::EffectiveFonts(Source);
            const auto Areas = Fonts["areas"].toObject();
            const auto Custom = [&](const char* Key) { return Areas[QLatin1StringView(Key)] == "custom"; };
            screen_ = DisplayFont(Fonts, "dialog");
            menu_ = DisplayFont(Fonts, "menu");
            list_ = DisplayFont(Fonts, "list");
            header_ = Custom("header") ? AreaFont(Fonts, "header") : Areas["header"] == "screen" ? screen_ : list_;
            if (Custom("otherColumns")) {
                const auto Other = AreaFont(Fonts, "otherColumns");
                otherFamily_ = Other.family();
                otherPx_ = DisplayFontPx(Other);
            } else otherPx_ = DisplayFontPx(list_) - (Areas["otherColumns"] == "list" ? 0 : 1);
            if (Custom("thumbnailCaption")) {
                // 캡션은 기준 글꼴 × 12.5 / 기준 px 로 그린다. 직접 지정 크기가 그대로 나오게 목록 기준(21)으로 역산한다.
                caption_ = AreaFont(Fonts, "thumbnailCaption");
                captionPx_ = DisplayFontPx(caption_);
                caption_.setPointSizeF(captionPx_ * 21 / 12.5 * 0.75);
                captionBase_ = 21;
            } else {
                const bool Caption = Areas["thumbnailCaption"] == "screen";
                caption_ = Caption ? screen_ : list_;
                captionBase_ = Caption ? 15 : 21;
                captionPx_ = 12.5 * DisplayFontPx(caption_) / captionBase_;
            }
            grid_ = Custom("systemGrid") ? AreaFont(Fonts, "systemGrid") : Areas["systemGrid"] == "list" ? list_ : screen_;
            screenCode_ = Areas["code"] == "screen";
            if (Custom("code")) code_ = AreaFont(Fonts, "code");
            viewer_ = Areas["documentChrome"] == "viewer";
            chrome_ = Custom("documentChrome") ? AreaFont(Fonts, "documentChrome") : screen_;
        }
        QFont screen_, menu_, list_, header_, caption_, grid_, chrome_;
        // 비어 있으면 다른 컬럼은 각 셀의 글꼴 종류(목록 글꼴 · 파일 그룹 글꼴)를 따른다.
        QString otherFamily_;
        std::optional<QFont> code_;
        int otherPx_, captionBase_;
        qreal captionPx_;
        bool screenCode_, viewer_;
    };
}
