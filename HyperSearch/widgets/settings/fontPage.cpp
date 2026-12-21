#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 모듈
#include "runtime/fontBinding.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFontDatabase>
#include <QSpinBox>

namespace hc::search
{
    using namespace settingsUi;

    namespace
    {
        const QStringList Areas{"list","header","preview"};

        QComboBox* families(QWidget* Parent,QString Role,QRect Area)
        {
            auto* Box = new QComboBox(Parent);
            Box->setObjectName(Role+".family");
            Box->setGeometry(Area);
            Box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            setFace(Box,Area.height()==24 ? 13 : 15);
            for (const auto& Family : QFontDatabase::families()) Box->addItem(Family,Family);
            Box->setMaxVisibleItems(16);
            return Box;
        }

        void showFamily(QComboBox* Box,const FontBinding& Binding,QString Role,QFont Font)
        {
            const auto Requested = Binding.missing_.value(Role,Font.family());
            int I = Box->findData(Requested);
            if (I<0) {
                Box->addItem(Binding.Caption(Role,Font),Requested);
                I = Box->count()-1;
            }
            Box->setCurrentIndex(I);
            Box->setToolTip(Binding.Warning(Role,Font));
        }
    }

    void SettingsDialog::fontPage(QWidget* Page)
    {
        auto* Reset = Button(Page,"resetFont",tr("이 페이지 기본값 복원(R)"),{677,24,203,32});
        Reset->setShortcut(QKeySequence("Alt+R"));
        connect(Reset,&QToolButton::clicked,this,[this]{
            draft_.pages_["font"] = defaults::search::Settings()["font"];
            updateFonts();
        });
        auto* Base = Card(Page,"basicFonts",tr("기본"),{0,88,880,332});
        auto* Region = Card(Page,"areaFonts",tr("영역별"),{0,436,880,228});
        const auto Edit = [this](QString Role,QString Key,QJsonValue Value){
            if (refreshing_) return;
            auto Item = page("font")[Role].toObject();
            Item[Key] = Value;
            set("font",Role,Item);
            if (Role=="screen") set("font","roles",FontBinding::Roles(Item["pixels"].toInt()));
            updateFonts();
        };
        const auto Controls = [Edit](QString Role,QWidget* Parent,QRect FamilyRect,QWidget* Sizes,QRect SizeRect) {
            auto* Family = families(Parent,Role,FamilyRect);
            auto* Size = new QSpinBox(Sizes);
            Size->setObjectName(Role+".pixels");
            Size->setGeometry(SizeRect);
            Size->setRange(Role=="screen" ? 10 : 8,Role=="screen" || Role=="mono" || Role=="preview" ? 32 : 96);
            Size->setSuffix(" px");
            Size->setKeyboardTracking(false);
            setFace(Size,SizeRect.height()==24 ? 13 : 15);
            QObject::connect(Size,&QSpinBox::valueChanged,Size,[Edit,Role](int Px){ Edit(Role,"pixels",Px); });
            QObject::connect(Family,&QComboBox::currentIndexChanged,Family,[Edit,Role,Family]{
                Edit(Role,"family",Family->currentData().toString());
            });
        };
        for (int I=0;I<2;++I) {
            const int Y = 61+48*I;
            Label(Base,I ? tr("고정폭 글꼴") : tr("화면 글꼴"),{17,Y-2,411,20});
            Label(Base,I ? tr("조건 구문 · 상태 줄 구문 · 키 칩 · 텍스트 · 코드 미리 보기") :
                tr("검색어 칸 · 단추 · 필터 · 미리 보기 속성 · 상태 줄 · 대화상자"),{17,Y+18,411,16},12,T::Fg2);
            Controls(I ? "mono" : "screen",Base,{439,Y,320,32},Base,{767,Y,96,32});
        }
        roles_ = Table(Base,"roleTable",{17,153,846,162},
            {tr("역할별 크기 (화면 글꼴에 비례)"),tr("견본"),tr("15 px (기본)"),tr("지금 초안")},{321,253,135,135});
        roles_->setSelectionMode(QAbstractItemView::NoSelection);
        roles_->setRowCount(4);
        const QStringList Names{tr("본문 · 단추 · 입력칸"),tr("검색어 칸"),tr("페이지 · 대화상자 제목"),tr("설명 · 상태 줄 · 키 칩")};
        const QStringList Examples{tr("확인(O) · 취소(C)"),"2026 ext:pdf",tr("글꼴"),tr("일치 24개 · 1.8 ms")};
        const int Sizes[]{15,16,20,12};
        for (int I=0;I<4;++I) {
            Cell(roles_,I,0,Names[I]);
            Cell(roles_,I,1,Examples[I]);
            Cell(roles_,I,2,QString::number(Sizes[I])+" px");
            roles_->item(I,2)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        }
        auto* Holder = new QWidget;
        roles_->setCellWidget(3,1,Holder);
        Chips(Holder,{"Ctrl+S"})->setGeometry(105,0,88,32);
        areas_ = Table(Region,"areaTable",{17,57,846,130},{tr("영역"),tr("방식"),tr("글꼴"),tr("크기")},{287,213,230,114});
        areas_->setSelectionMode(QAbstractItemView::NoSelection);
        areas_->setRowCount(3);
        const QStringList Titles{tr("결과 목록"),tr("열 머리"),tr("미리 보기 텍스트")};
        const QStringList Detail{tr("이름 · 경로 · 크기 · 날짜 열, 행 높이"),tr("열 이름 줄"),tr("텍스트 · 코드 뷰어")};
        const QStringList Inherit{"hc","list","mono"};
        const QStringList Labels{tr("HC 파일 목록 글꼴 따름"),tr("목록 따름"),tr("고정폭 따름")};
        for (int I=0;I<3;++I) {
            const auto Role = Areas[I];
            for (int J=0;J<4;++J) {
                Cell(areas_,I,J,{});
                areas_->setCellWidget(I,J,new QWidget);
            }
            auto* Container = areas_->cellWidget(I,0);
            auto* Title = Label(Container,Titles[I],{12,0,170,32},14);
            const int X = 18+Title->fontMetrics().horizontalAdvance(Titles[I]);
            Label(Container,Detail[I],{X,0,285-X,32},12,T::Fg2);
            auto* Choice = Combo(areas_->cellWidget(I,1),Role+".mode",{12,4,188,24},
                {{Inherit[I],Labels[I]},{"screen",tr("화면 글꼴 따름")},{"custom",tr("직접 지정")}},Inherit[I]);
            setFace(Choice,14);
            connect(Choice,&QComboBox::currentIndexChanged,this,[Edit,Role,Choice]{ Edit(Role,"mode",Choice->currentData().toString()); });
            Controls(Role,areas_->cellWidget(I,2),{8,4,214,24},areas_->cellWidget(I,3),{8,4,98,24});
        }
        Label(Region,tr("결과 목록: HC 파일 목록 글꼴 따름(기본, HC 에서 바꾸면 따라옴) · 화면 글꼴 따름 · 직접 지정 — 행 높이는 HC 공식"),
            {17,195,846,16},12,T::Fg3);
        updateFonts();
    }

    void SettingsDialog::updateFonts()
    {
        QScopedValueRollback Guard(refreshing_,true);
        auto* Page = pages_["font"];
        const auto Fonts = page("font");
        const FontBinding Binding(Fonts,services_.product_);
        const auto Roles = FontBinding::Roles(Binding.screen_.pixelSize());
        const QStringList Keys{"body","query","title","description"};
        for (int I=0;I<4;++I) {
            auto Example = Binding.screen_;
            Example.setPixelSize(Roles[Keys[I]].toInt());
            roles_->item(I,1)->setFont(Example);
            Cell(roles_,I,3,QString::number(Example.pixelSize())+" px");
            roles_->item(I,3)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        }
        const QList<QFont> Resolved{Binding.screen_,Binding.mono_,Binding.list_,Binding.header_,Binding.preview_};
        const auto Ids = QStringList{"screen","mono"}+Areas;
        for (int I=0;I<Ids.size();++I) {
            const auto Role = Ids[I];
            const auto F = Resolved[I];
            auto* Family = Page->findChild<QComboBox*>(Role+".family");
            auto* Size = Page->findChild<QSpinBox*>(Role+".pixels");
            const auto Mode = Fonts[Role].toObject()["mode"].toString();
            const bool Direct = I<2 || Mode=="custom";
            Family->setVisible(Direct);
            Size->setVisible(Direct);
            if (Direct) {
                showFamily(Family,Binding,Role,F);
                Size->setValue(F.pixelSize());
            }
            if (I<2) continue;
            auto* Choice = Page->findChild<QComboBox*>(Role+".mode");
            Choice->setCurrentIndex(std::max(0,Choice->findData(Mode)));
            Cell(areas_,I-2,2,Direct ? QString() : Binding.Caption(Role,F),T::Fg2);
            Cell(areas_,I-2,3,Direct ? QString() : QString::number(F.pixelSize())+" px",T::Fg2);
            areas_->cellWidget(I-2,2)->setToolTip(Binding.Warning(Role,F));
        }
        updateList();
    }
}
