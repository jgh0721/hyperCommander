#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QSpinBox>

namespace hc::search
{
    using namespace settingsUi;

    void SettingsDialog::dockPage(QWidget* Page)
    {
        auto* Tools = Card(Page,"tools",tr("도구 창"),{0,88,432,194});
        choice(Tools,"dock","filter",tr("필터 창"),57,222,
            {{"left",tr("도킹 — 왼쪽")},{"auto",tr("자동 숨김 — 왼쪽")},{"closed",tr("닫기")}});
        choice(Tools,"dock","preview",tr("미리 보기 창"),97,222,
            {{"right",tr("도킹 — 오른쪽")},{"auto",tr("자동 숨김 — 오른쪽")},{"closed",tr("닫기")}});
        check(Tools,"dock","restore",tr("창 크기와 도킹 상태를 다음에도 쓰기"),137,40);
        auto* View = Card(Page,"previewSettings",tr("미리 보기"),{448,88,432,186});
        check(View,"dock","follow",tr("선택 따라가기")+KeySuffix(draft_,"follow"),57);
        number(View,"dock","maxMB",tr("미리 볼 크기"),97,1,65536," MB");
        View->findChild<QSpinBox*>("maxMB")->resize(96,32);
        Label(View,tr("넘으면 속성만"),{297,97,118,32},12,T::Fg3);
        Field(View,137,tr("뷰어 고르기"));
        Label(View,tr("HC 설정 › 미리 보기 규칙을 같이 씁니다"),{193,137,222,32},12,T::Fg2);
        auto* Groups = Card(Page,"groups",tr("필터 묶음과 종류"),{0,298,880,268});
        connect(Button(Groups,"editGroups",tr("편집"),{735,9,42,24}),&QToolButton::clicked,this,&SettingsDialog::editGroups);
        connect(Button(Groups,"resetGroups",tr("기본값으로"),{785,9,78,24}),&QToolButton::clicked,this,[this]{
            draft_.facets_ = DefaultFacets();
            updateFacets();
        });
        facets_ = Table(Groups,"facetTable",{17,57,846,194},{tr("보이기"),tr("묶음 · 종류"),tr("조건")},{84,186,574});
        facets_->setSelectionMode(QAbstractItemView::NoSelection);
        connect(facets_,&QTableWidget::cellDoubleClicked,this,[this](int Row){ if (Row+1<facets_->rowCount()) editGroups(); });
        updateFacets();
    }

    void SettingsDialog::updateFacets()
    {
        facets_->setRowCount(0);
        const auto Add = [this](QString Title,QString Condition,QList<int> Groups,int Item = -1){
            const int Row = facets_->rowCount();
            facets_->insertRow(Row);
            const bool Enabled = !Groups.empty();
            int Active = 0;
            for (int Index : Groups) {
                const auto& Group = draft_.facets_[Index];
                if (Group.enabled_ && (Item<0 || Group.options_[Item].enabled_)) ++Active;
            }
            auto* Box = Tick(facets_,Row,Enabled,Active>0,"facet"+QString::number(Row));
            Box->setAccessibleName(Title);
            if (Active && Active<Groups.size()) Box->setCheckState(Qt::PartiallyChecked);
            connect(Box,&QCheckBox::clicked,this,[this,Groups,Item,Box](bool On){
                Box->setTristate(false);
                for (int Index : Groups) {
                    auto& Group = draft_.facets_[Index];
                    if (Item<0) Group.enabled_ = On;
                    else {
                        if (On) Group.enabled_ = true;
                        Group.options_[Item].enabled_ = On;
                    }
                }
            });
            Cell(facets_,Row,1,Title,Enabled ? T::Fg : T::Fg3);
            Cell(facets_,Row,2,Condition,Enabled ? T::Fg : T::Fg3);
            if (Enabled) {
                auto Font = searchMono();
                Font.setPixelSize(Font.pixelSize()+1);
                facets_->item(Row,2)->setFont(Font);
            }
        };
        QStringList Drives;
        for (const auto& Volume : services_.volumes_) Drives << QDir::toNativeSeparators(Volume.toObject()["root"].toString());
        const auto& Groups = draft_.facets_;
        for (int I=0;I<Groups.size();++I) {
            const auto& G = Groups[I];
            if (G.id_=="vol") Add(G.title_,Drives.join(" · ")+tr(" (색인된 볼륨)"),{I});
            else if (G.id_=="kind") {
                bool Found = false;
                for (int J=0;J<G.options_.size();++J) {
                    const auto& Item = G.options_[J];
                    if (Item.id_!="doc" && Item.id_!="img") continue;
                    Add(G.title_+" · "+Item.label_,Item.expression_,{I},J);
                    Found = true;
                }
                if (!Found) Add(G.title_,G.key_+":",{I});
            } else if (G.id_=="date" && I+2<Groups.size() && Groups[I+1].id_=="size" && Groups[I+2].id_=="attr") {
                auto First = [](const FacetGroup& Group){ return Group.options_.value(0).expression_+" …"; };
                QStringList Attributes;
                for (const auto& Item : Groups[I+2].options_) Attributes << Item.expression_.section(':',-1);
                Add(G.title_+" · "+Groups[I+1].title_+" · "+Groups[I+2].title_,
                    First(G)+" · "+First(Groups[I+1])+" · "+Groups[I+2].key_+":"+Attributes.join(" · "),{I,I+1,I+2});
                I+=2;
            } else Add(G.title_,G.options_.isEmpty() ? G.key_+":" : G.options_.first().expression_+" …",{I});
        }
        Add(tr("미디어 태그"),tr("필터 묶음 없음 — 검색어에 artist: · year: · tag.photo.camera: 처럼 씀(결정 8)"),{});
    }
}
