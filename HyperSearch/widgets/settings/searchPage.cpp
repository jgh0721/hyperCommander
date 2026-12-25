#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QSpinBox>

namespace hc::search
{
    using namespace settingsUi;

    QList<QPair<QString,QString>> SettingsDialog::scopes() const
    {
        QList<QPair<QString,QString>> Items;
        QStringList Drives;
        const auto Computers = services_.peers_.Computers();
        const auto Add = [&](QString Root) {
            if (Root.isEmpty()) return;
            const auto Pair = qMakePair(Root,ScopeText(Root,Computers));
            if (!Items.contains(Pair)) Items << Pair;
        };
        for (const auto& V : services_.volumes_) {
            auto Root = V.toObject()["root"].toString();
            Add(Root);
            if (Root.size()>=2 && Root[1]==':') Root.truncate(2);
            if (!Root.isEmpty() && !Drives.contains(Root)) Drives << Root;
        }
        for (const auto& Pc : Computers) Add("hc://"+Pc.id_);
        for (const auto& Root : services_.folders_) Add(Root);
        Add(page("search")["scope"].toString());
        Items.prepend({{},Drives.isEmpty() ? tr("모든 볼륨") : tr("모든 볼륨 (%1)").arg(Drives.join(' '))});
        return Items;
    }

    void SettingsDialog::number(QWidget* Parent,QString Page,QString Key,QString Title,int Y,int Min,int Max,QString Unit)
    {
        Field(Parent,Y,Title);
        auto* Spin = new QSpinBox(Parent);
        Spin->setObjectName(Key);
        Spin->setAccessibleName(Title);
        Spin->setGeometry(193,Y,Unit.isEmpty() ? 96 : 120,32);
        setFace(Spin,15);
        Spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
        Spin->setAlignment(Qt::AlignRight);
        Spin->setGroupSeparatorShown(true);
        Spin->setRange(Min,Max);
        Spin->setSuffix(Unit);
        Spin->setValue(page(Page)[Key].toInt());
        connect(Spin,&QSpinBox::valueChanged,this,[this,Page,Key](int N){ set(Page,Key,N); });
    }

    void SettingsDialog::searchPage(QWidget* Page)
    {
        auto* Match = Card(Page,"match",tr("범위와 일치"),{0,88,880,266});
        Match->setToolTip(tr("대소문자 단어 경로 정규식 지연 시간 구문"));
        choice(Match,"search","scope",tr("기본 범위"),57,320,scopes());
        Field(Match,97,tr("기본 일치 방법"));
        const QStringList Titles{"Aa",tr("단어"),tr("경로"),".*"};
        const int Known = page("layout")["knownOptions"].toInt(index::SdkOptions);
        const auto Segment = new Strip(Match,"matchOptions",32,[](QPainter& P,const Colors& C,QRect R){
            P.fillRect(R,C[T::Surface]);
            frame(P,R,C[T::Foot],C[T::Line]);
        });
        Segment->setGeometry(193,97,220,32);
        for (int I=0;I<4;++I) {
            const int Bit = 1<<I;
            auto* B = Button(Segment,"option"+QString::number(I),Titles[I],{2+I*54,2,54,28},BarButton::Segment);
            B->setCheckable(true);
            B->setChecked(page("search")["options"].toInt() & Bit);
            B->setEnabled(Known & Bit);
            if (!B->isEnabled()) B->setToolTip(tr("색인기가 이 검색 옵션을 지원하지 않습니다."));
            connect(B,&QAbstractButton::toggled,this,[this,Bit](bool On){
                const auto Value = page("search")["options"].toInt();
                set("search","options",On ? Value|Bit : Value&~Bit);
            });
        }
        number(Match,"search","delayMs",tr("입력 뒤 찾기까지"),137,0,60000," ms");
        Label(Match,tr("HC 빠른 찾기와 같은 값"),{321,137,520,32},12,T::Fg3);
        check(Match,"search","initials",tr("한글 초성으로도 찾기 (ㅅㅇㄱㅎ → 사업계획)"),177);
        check(Match,"search","partialLast",tr("입력 중인 마지막 조건은 후보가 있으면 오류로 보지 않기"),217);
        auto* Result = Card(Page,"receive",tr("결과 받기"),{0,370,880,274});
        number(Result,"search","pageSize",tr("한 번에 받을 결과"),57,1,1000,tr(" 행"));
        Label(Result,tr("색인기 한 페이지 최대 1,000"),{321,57,520,32},12,T::Fg3);
        const QStringList Ids{"name","path","size","modified"};
        const QStringList Order{tr("이름"),tr("경로"),tr("크기"),tr("수정한 날짜")};
        QList<QPair<QString,QString>> Items;
        for (int I=0;I<4;++I) {
            Items.append({Ids[I],Order[I]+" ↑"});
            Items.append({Ids[I]+"-",Order[I]+" ↓"});
        }
        Field(Result,97,tr("처음 정렬"));
        auto* Sort = Combo(Result,"sort",{193,97,320,32},Items,
            page("search")["sort"].toString()+(page("search")["descending"].toBool() ? "-" : ""));
        connect(Sort,&QComboBox::currentIndexChanged,this,[this,Sort] {
            auto Key = Sort->currentData().toString();
            set("search","descending",Key.endsWith('-'));
            set("search","sort",Key.remove('-'));
        });
        check(Result,"search","hideInaccessible",tr("내가 열 수 없는 폴더의 항목 숨기기 — HC 파일 색인 설정과 같은 값"),137);
        check(Result,"search","everythingFallback",tr("색인기에 연결할 수 없으면 Everything 으로 찾기 (HC 검색 엔진이 ‘자동’ 일 때)"),177)
            ->setEnabled(services_.automatic_);
        check(Result,"search","content",tr("내용 검색 쓰기 (Alt+2) — HC 파일 색인 › 내용 색인이 켜져 있어야 하고 서비스 모드에서는 쓸 수 없음"),217,40)
            ->setEnabled(!page("layout")["knownService"].toBool() && stats_["mode"]!="service");
    }
}
