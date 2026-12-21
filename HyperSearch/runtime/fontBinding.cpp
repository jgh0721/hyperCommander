#include "stdafx.h"
#include "fontBinding.hpp"

/// 고유 라이브러리
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/productFont.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFontDatabase>
#include <QFontInfo>

namespace hc::search
{
    QJsonObject FontBinding::Roles(int Pixels)
    {
        const auto Px = [Pixels](int Base){ return qRound(Base*Pixels/15.); };
        return {{"body",Pixels},{"query",Px(16)},{"title",Px(20)},{"description",Px(12)}};
    }

    QJsonObject FontBinding::Initial(const QJsonObject& Product)
    {
        const auto General = Product["general"].toObject();
        const theme::AreaFonts Hc(Product["appearance"].toObject()["fonts"].toObject());
        const auto Record = [](QString Family,int Size) {
            return QJsonObject{{"mode","custom"},{"family",Family},{"pixels",std::clamp(Size,8,96)}};
        };
        const int Px = std::clamp(theme::DisplayFontPx(Hc.screen_),10,32);
        return {{"screen",Record(Hc.screen_.family(),Px)},{"roles",Roles(Px)},
            {"mono",Record(General["monoFontFamily"].toString(defaults::MonoFontFamily),std::clamp(General["monoFontPx"].toInt(defaults::MonoFontPx),8,32))}};
    }

    FontBinding::FontBinding(QJsonObject Fonts,const QJsonObject& Product)
    {
        fonts::RegisterBundledFonts();
        const auto Resolve = [this](QString Role,QString Family,int Pixels,QString Fallback) {
            // 요청한 이름은 설정에 보존한다. 나중에 글꼴을 설치하면 자동으로 다시 선택한다.
            if (!QFontDatabase::hasFamily(Family) && !QFontInfo(QFont(Family)).exactMatch()) {
                missing_.insert(Role,Family);
                Family = QFontInfo(QFont(Fallback)).family();
            }
            QFont Font(Family);
            Font.setPixelSize(std::clamp(Pixels,8,96));
            Font.setHintingPreference(QFont::PreferNoHinting);
            return Font;
        };
        const auto Custom = [&](QString Role,QString Fallback) {
            const auto F = Fonts[Role].toObject();
            return Resolve(Role,F["family"].toString(Fallback),F["pixels"].toInt(15),Fallback);
        };
        const auto Follow = [this](QString Role,QString Base,QFont Font) {
            if (missing_.contains(Base)) missing_[Role] = missing_[Base];
            return Font;
        };
        screen_ = Custom("screen","Malgun Gothic");
        mono_ = Custom("mono",defaults::MonoFontFamily);
        const theme::AreaFonts Hc(Product["appearance"].toObject()["fonts"].toObject());
        const auto Mode = Fonts["list"].toObject()["mode"].toString();
        list_ = Mode=="screen" ? Follow("list","screen",screen_) : Mode=="custom" ? Custom("list","D2Coding ligature")
            : Resolve("list",Hc.list_.family(),theme::DisplayFontPx(Hc.list_),"D2Coding ligature");
        other_ = list_;
        if (Mode=="hc") other_ = Resolve("other",Hc.otherFamily_.isEmpty() ? list_.family() : Hc.otherFamily_,
            Hc.otherPx_,list_.family());
        else if (Mode=="custom") other_.setPixelSize(std::max(8,list_.pixelSize()-1));
        const auto Head = Fonts["header"].toObject()["mode"].toString();
        header_ = Head=="screen" ? Follow("header","screen",screen_) : Head=="custom" ? Custom("header",list_.family())
            : Follow("header","list",list_);
        const auto Preview = Fonts["preview"].toObject()["mode"].toString();
        preview_ = Preview=="screen" ? Follow("preview","screen",screen_) : Preview=="custom" ? Custom("preview",mono_.family())
            : Follow("preview","mono",mono_);
    }

    QString FontBinding::Caption(const QString& Role,const QFont& Font) const
    {
        return missing_.contains(Role) ? missing_.value(Role)+" → "+Font.family() : Font.family();
    }

    QString FontBinding::Warning(const QString& Role,const QFont& Font) const
    {
        return missing_.contains(Role) ? QString("%1 글꼴이 없어 %2 글꼴로 표시합니다.").arg(missing_.value(Role),Font.family()) : Font.family();
    }
}
