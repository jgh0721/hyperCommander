#pragma once
#include "productDefaults.hpp"
#include <QFont>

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

    // 실제 패널과 초안 미리보기가 같은 기준으로 계산한다.
    struct AreaFonts
    {
        explicit AreaFonts(const QJsonObject& Source)
        {
            const auto Fonts = hc::defaults::EffectiveFonts(Source);
            const auto Areas = Fonts["areas"].toObject();
            screen_ = DisplayFont(Fonts, "dialog");
            menu_ = DisplayFont(Fonts, "menu");
            list_ = DisplayFont(Fonts, "list");
            header_ = Areas["header"] == "screen" ? screen_ : list_;
            otherPx_ = DisplayFontPx(list_) - (Areas["otherColumns"] == "list" ? 0 : 1);
            const bool Caption = Areas["thumbnailCaption"] == "screen";
            caption_ = Caption ? screen_ : list_;
            captionBase_ = Caption ? 15 : 21;
            grid_ = Areas["systemGrid"] == "list" ? list_ : screen_;
            screenCode_ = Areas["code"] == "screen";
            viewer_ = Areas["documentChrome"] == "viewer";
        }
        QFont screen_, menu_, list_, header_, caption_, grid_;
        int otherPx_, captionBase_;
        bool screenCode_, viewer_;
    };
}
