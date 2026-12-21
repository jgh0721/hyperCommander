#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 모듈
#include "runtime/fontBinding.hpp"

namespace hc::search
{
    using namespace settingsUi;

    namespace
    {
        QString widthKey(const QJsonObject& List,const QJsonObject& Fonts)
        {
            if (List["lines"].toInt()==2) return "twoLineWidths";
            return Fonts["list"].toObject()["mode"]=="screen" ? "screenWidths" : "widths";
        }

        // 드래그 저장값은 상대 가중치다. 누적 경계를 반올림해 정수 백분율의 합을 유지한다.
        QJsonArray percentages(QJsonArray Values,int Index = -1,int Width = 0)
        {
            double Total = 0, Sum = 0;
            for (int I=0;I<Values.size();++I) if (I!=Index) Total += std::max(1,Values[I].toInt());
            int Used = 0;
            for (int I=0;I<Values.size();++I) {
                if (I==Index) { Values[I] = Width; continue; }
                Sum += std::max(1,Values[I].toInt());
                const int Left = Values.size()-I-1-int(Index>I);
                const int End = std::clamp(qRound((100-Width)*Sum/Total),Used+1,100-Width-Left);
                Values[I] = End-Used;
                Used = End;
            }
            return Values;
        }
    }

    void SettingsDialog::listPage(QWidget* Page)
    {
        auto* Box = Card(Page,"listRows",tr("글꼴과 행"),{0,88,880,266});
        Field(Box,57,tr("목록 글꼴"));
        auto* Summary = new QLineEdit(Box);
        Summary->setObjectName("listSummary");
        Summary->setReadOnly(true);
        Summary->setGeometry(193,57,360,32);
        connect(Button(Box,"toFonts",tr("글꼴에서 바꾸기"),{561,57,144,32}),&QAbstractButton::clicked,this,[this] {
            find_->clear();
            SelectPage("font");
        });
        Field(Box,97,tr("행 밀도"));
        const QStringList Density{"compact","normal","spacious"};
        auto* D = Segments(Box,"density",{193,97,190,32},{tr("조밀"),tr("보통"),tr("여유")},
            Density.indexOf(page("list")["density"].toString()));
        connect(D,&QButtonGroup::idClicked,this,[this,Density](int I){ set("list","density",Density[I]); });
        Field(Box,137,tr("목록 모양"));
        auto* L = Segments(Box,"lines",{193,137,114,32},{tr("1줄"),tr("2줄")},page("list")["lines"].toInt()-1);
        connect(L,&QButtonGroup::idClicked,this,[this](int I){ set("list","lines",I+1); updateList(); });
        check(Box,"list","highlight",tr("일치한 글자 강조"),177);
        Label(Box,tr("목록 글꼴은 ‘글꼴’ › 영역별에서 정합니다(결정 3). 행 높이는 HC 와 같은 공식 — 1줄 30 · 2줄 56."),
            {193,217,670,32},12,T::Fg3);
        auto* Columns = Card(Page,"listColumns",tr("열"),{0,370,880,292});
        columns_ = Table(Columns,"columns",{17,57,846,194},{tr("보이기"),tr("열"),tr("정렬"),tr("너비")},{84,254,253,253});
        columns_->setSelectionMode(QAbstractItemView::NoSelection);
        columns_->setRowCount(5);
        columns_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        const QStringList Titles{tr("이름 (늘)"),tr("경로"),tr("크기"),tr("수정한 날짜"),tr("속성")};
        for (int I=0;I<5;++I) {
            auto* Box = Tick(columns_,I,I!=0,page("list")["visible"].toArray()[I].toBool(),"visible"+QString::number(I));
            Box->setAccessibleName(Titles[I]);
            connect(Box,&QCheckBox::toggled,this,[this,I](bool Enabled) {
                auto Visible = page("list")["visible"].toArray();
                Visible[I] = Enabled;
                set("list","visible",Visible);
            });
            Cell(columns_,I,1,Titles[I]);
            Cell(columns_,I,2,I==4 ? tr("정렬 안 함") : tr("색인기"),I==4 ? T::Fg3 : T::Fg);
            for (int J=0;J<3;++J) columns_->item(I,J)->setFlags(Qt::ItemIsEnabled);
        }
        connect(columns_,&QTableWidget::cellChanged,this,[this](int Row,int Column){
            if (Column==3) resizeColumn(Row,columns_->item(Row,Column)->text().remove('%').trimmed().toInt());
        });
        Label(Columns,tr("만든 날짜 · 종류는 색인기가 주지 않아 행마다 파일을 열어야 하므로 열로 두지 않고 미리 보기 속성에 보입니다."),
            {17,259,846,16},12,T::Fg3);
        updateList();
    }

    void SettingsDialog::resizeColumn(int Index,int Width)
    {
        const auto Key = widthKey(page("list"),page("font"));
        const auto Values = page("list")[Key].toArray();
        if (Key=="twoLineWidths" && Index>1) --Index;
        if (Width>=1 && Width<=101-Values.size()) set("list",Key,percentages(Values,Index,Width));
        updateList();
    }

    void SettingsDialog::updateList()
    {
        const auto Fonts = page("font");
        const auto Mode = Fonts["list"].toObject()["mode"].toString();
        const FontBinding Bound(Fonts,services_.product_);
        const auto Prefix = Mode=="screen" ? tr("화면 글꼴 따름") : Mode=="hc" ? tr("HC 파일 목록 글꼴 따름") : tr("직접 지정");
        const auto Text = tr("%1 — %2 %3 px").arg(Prefix,Bound.Caption("list",Bound.list_)).arg(Bound.list_.pixelSize());
        auto* Summary = pages_["list"]->findChild<QLineEdit*>("listSummary");
        Summary->setText(Summary->fontMetrics().elidedText(Text,Qt::ElideRight,326));
        Summary->setToolTip(Bound.missing_.contains("list") ? Bound.Warning("list",Bound.list_) : Text);
        Summary->setCursorPosition(0);
        const auto Key = widthKey(page("list"),Fonts);
        const bool Two = Key=="twoLineWidths";
        const auto Ratios = percentages(page("list")[Key].toArray());
        const QSignalBlocker Guard(columns_);
        columns_->findChild<QCheckBox*>("visible1")->setEnabled(!Two);
        for (int I=0;I<5;++I) {
            const bool Combined = I==1 && Two;
            if (!columns_->item(I,3)) Cell(columns_,I,3,{});
            auto* Item = columns_->item(I,3);
            const auto Text = Combined ? QString("—") : QString::number(Ratios[I-int(Two && I>1)].toInt())+" %";
            Item->setText(Text);
            Item->setToolTip(Text);
            Item->setFlags(Combined ? Qt::NoItemFlags : Qt::ItemIsEnabled | Qt::ItemIsEditable | Qt::ItemIsSelectable);
        }
    }
}
