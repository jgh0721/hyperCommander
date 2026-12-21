#include "stdafx.h"
#include "../settingsDialog.hpp"


namespace hc::search
{
    using namespace settingsUi;

    void SettingsDialog::completionPage(QWidget* Page)
    {
        auto* Complete = Card(Page,"suggest",tr("자동 완성"),{0,88,432,282});
        check(Complete,"complete","enabled",tr("입력할 때 후보 보이기"),57);
        number(Complete,"complete","limit",tr("후보 수"),97,1,1000);
        check(Complete,"complete","counts",tr("값 옆에 일치 수 보이기"),137);
        check(Complete,"complete","shortcuts",tr("이름이 맞는 파일 바로 가기"),177);
        Label(Complete,tr("일치 수는 후보마다 색인기에 개수만 묻습니다 — 입력이 100 ms 멈춘 뒤 한 번에 7개까지."),{193,217,222,48},12,T::Fg2);
        auto* History = Card(Page,"history",tr("검색 기록"),{448,88,432,194});
        number(History,"complete","historyLimit",tr("기억할 검색 수"),57,0,10000);
        check(History,"complete","confirmedOnly",tr("결과를 열거나 Enter 를 누른 검색만 남기기"),97,40);
        auto* Clear = Button(History,"clearHistory",tr("기록 지우기"),{193,145,114,32});
        Label(History,{},{315,145,100,32},12,T::Fg3)->setObjectName("historyCount");
        connect(Clear,&QAbstractButton::clicked,this,[this] {
            draft_.history_.Clear();
            refreshSaved(saved_->currentRow());
        });
        auto* Box = Card(Page,"saved",tr("저장한 검색"),{0,386,880,228});
        Box->setToolTip(tr("즐겨찾기 Ctrl+D"));
        saved_ = Table(Box,"savedTable",{17,57,846,130},{tr("이름"),tr("검색어")},{219,625});
        const auto Action = [this,Box](QString Id,QString Title,int X,int Width,auto Fn){
            auto* B = Button(Box,Id,Title,{X,9,Width,24});
            connect(B,&QAbstractButton::clicked,this,Fn);
        };
        Action("add",tr("추가"),605,42,[this]{ editSaved(false); });
        Action("rename",tr("이름 바꾸기"),655,82,[this]{ editSaved(true); });
        Action("delete",tr("지우기"),745,54,[this] {
            const int Row = saved_->currentRow();
            if (draft_.history_.Remove(Row)) refreshSaved(Row);
        });
        const auto Move = [this](int Delta) {
            const int Row = saved_->currentRow();
            if (draft_.history_.Move(Row,Row+Delta)) refreshSaved(Row+Delta);
        };
        Action("up","↑",807,24,[Move]{ Move(-1); });
        Action("down","↓",839,24,[Move]{ Move(1); });
        Label(Box,tr("검색 창에서 Ctrl+D 로 지금 검색을 저장합니다. 기록 · 저장한 검색은 HyperSearch.json 에 남습니다(결정 7)."),
            {17,195,846,16},12,T::Fg3);
        connect(saved_,&QTableWidget::cellDoubleClicked,this,[this]{ editSaved(true); });
        connect(saved_,&QTableWidget::currentCellChanged,this,[Box,this](int Row) {
            Box->findChild<QWidget*>("up")->setEnabled(Row>0);
            Box->findChild<QWidget*>("down")->setEnabled(Row>=0 && Row+1<saved_->rowCount());
        });
        refreshSaved(0);
    }

    void SettingsDialog::refreshSaved(int Selection)
    {
        const auto& Items = draft_.history_.Saved();
        auto* Page = pages_["complete"];
        Page->findChild<QLabel*>("historyCount")->setText(tr("지금 %1개").arg(draft_.history_.Recent().size()));
        saved_->setRowCount(0);
        saved_->setRowCount(Items.size());
        for (int Row=0; Row<Items.size(); ++Row) {
            Cell(saved_,Row,0,Items[Row].name_);
            Cell(saved_,Row,1,Items[Row].query_,T::Fg2);
        }
        for (auto Id : {"rename","delete","up","down"}) Page->findChild<QWidget*>(Id)->setEnabled(!Items.isEmpty());
        if (!Items.isEmpty()) saved_->setCurrentCell(std::clamp(Selection,0,int(Items.size())-1),0);
    }
}
