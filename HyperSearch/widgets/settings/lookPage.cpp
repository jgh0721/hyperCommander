#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 모듈
#include "runtime/hcBridge.hpp"

namespace hc::search
{
    using namespace settingsUi;

    void SettingsDialog::lookPage(QWidget* Page)
    {
        auto* Notice = new Strip(Page,"themeNotice",58,[](QPainter& P,const Colors& C,QRect R){
            frame(P,R,mix(C[T::Surface],C[T::Accent],8),mix(C[T::Line],C[T::Accent],36));
            paintGlyph(&P,G::Info,{17,11,16,16},C[T::Accent]);
        });
        Notice->setGeometry(0,88,880,58);
        Label(Notice,tr("HyperSearch 는 HC 의 테마 · 강조색을 그대로 따릅니다. 글꼴은 ‘글꼴’ 페이지에서 따로 정합니다. HyperCommander.json 을 읽기만 하고, 여기서는 바꾸지 않습니다."),
            {45,9,818,40},14);
        auto* CardBox = Card(Page,"theme",tr("지금 쓰는 값 (HC 설정)"),{0,162,880,194});
        Field(CardBox,61,tr("테마"));
        auto* Samples = new Strip(CardBox,"themeSamples",52,[](QPainter& P,const Colors& C,QRect R) {
            using namespace fm::style;
            P.fillRect(R,C[T::Surface]);
            for (int I=0;I<2;++I) {
                const auto& Sample = ThemeManager::instance().colors(I ? Variant::Dark : Variant::Light);
                const QRect Box(5+68*I,6,56,40);
                if (C.isDark()==bool(I)) frame(P,Box.adjusted(-3,-3,3,3),Qt::NoBrush,C[T::Accent],7);
                frame(P,Box,Sample[T::Surface],C[T::Line],4);
                P.fillRect(Box.left()+7,13,32,4,Sample[T::Accent]);
                P.fillRect(Box.left()+7,21,40,4,Sample[T::Line]);
            }
        });
        Samples->setGeometry(188,51,130,52);
        Label(CardBox,{},{329,57,540,40})->setObjectName("themeName");
        Field(CardBox,105,tr("강조색"));
        auto* Dot = new Strip(CardBox,"accentSample",20,[](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Surface]);
            P.setRenderHint(QPainter::Antialiasing);
            P.setBrush(C[T::Accent]);
            P.setPen(Qt::NoPen);
            P.drawEllipse(R);
        });
        Dot->setGeometry(193,111,20,20);
        Label(CardBox,{},{221,105,500,32},12)->setObjectName("accentHex");
        auto* Open = Button(CardBox,"hcTheme",tr("HC 설정 › 테마 색상 열기"),{193,145,206,32});
        Open->setEnabled(services_.bridge_!=nullptr);
        connect(Open,&QAbstractButton::clicked,this,[this]{ services_.bridge_->OpenSettings(HcBridge::Page::Theme); });
        Label(CardBox,tr("HC 를 띄워 그 페이지를 엽니다"),{407,145,440,32},12,T::Fg3);
        updateLook();
    }

    void SettingsDialog::updateLook()
    {
        const auto& C = themeColorsFor(this);
        auto* Page = pages_["look"];
        Page->findChild<QLabel*>("themeName")->setText(C.isDark() ? tr("종이색 · 다크") : tr("종이색 · 라이트"));
        Page->findChild<QLabel*>("accentHex")->setText(C[T::Accent].name().toUpper());
        Page->update();
    }

    void SettingsDialog::refreshTheme()
    {
        const auto& C = themeColorsFor(this);
        refreshFaces(this);
        for (auto* Text : findChildren<QLabel*>()) {
            if (!Text->property("ink").isValid()) continue;
            const auto Ink = Text==footer_ && failure_.error_==SettingsResult::Save ? T::Danger : T(Text->property("ink").toInt());
            auto Colors = Text->palette();
            Colors.setColor(QPalette::WindowText,C[Ink]);
            Text->setPalette(Colors);
        }
        updateLook();
        updateFonts();
        updateFacets();
        update();
    }
}
