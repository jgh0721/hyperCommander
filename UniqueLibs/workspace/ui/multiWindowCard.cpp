#include "stdafx.h"
#include "multiWindowCard.hpp"

/// 모듈

/// UIs
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmwidgets/Switch.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QComboBox>
#include <QGridLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
MultiWindowCard::MultiWindowCard(QWidget* Parent) : fm::ui::Card(tr("여러 창"), Parent)
{
    setObjectName("hc.settings.workspace.windows");
    auto* Rows = new QVBoxLayout(this);
    Rows->setContentsMargins(16, 16, 16, 16);
    Rows->setSpacing(8);
    auto* Grid = new QGridLayout;
    Grid->setHorizontalSpacing(16);
    Grid->setVerticalSpacing(8);
    Grid->setColumnStretch(0, 1);
    Grid->setColumnMinimumWidth(2, 24);
    Grid->setColumnStretch(3, 1);
    Rows->addLayout(Grid);

    const auto Label = [](const QString& Text, QWidget* Buddy) {
        auto* Caption = new TextLabel(Text);
        Caption->setWordWrap(true);
        Caption->setMinimumHeight(32);
        Caption->setBuddy(Buddy);
        Buddy->setAccessibleName(QString(Text).remove('&'));
        return Caption;
    };
    const auto Choice = [&](int Row, int Column, const char* Name, const QString& Text, const QStringList& Names) {
        auto* Combo = new QComboBox;
        Combo->setObjectName(QStringLiteral("hc.settings.workspace.") + QLatin1String(Name));
        Combo->addItems(Names);
        Combo->setMinimumWidth(208);
        Combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        Combo->setSizePolicy(QSizePolicy::Fixed, Combo->sizePolicy().verticalPolicy());
        Grid->addWidget(Label(Text, Combo), Row, Column);
        Grid->addWidget(Combo, Row, Column + 1, Qt::AlignVCenter);
        connect(Combo, &QComboBox::currentIndexChanged, this, &MultiWindowCard::edited);
        return Combo;
    };
    newWindow_ = Choice(0, 0, "newWindow", tr("떠 있지 않은 것을 고르면(&N)"), {tr("이 창에서 바꾸기"), tr("새 창으로 열기")});
    bringHere_ = Choice(0, 3, "bringHere", tr("다른 창의 것을 고르면(&G)"), {tr("그 창으로 가기"), tr("이 창으로 가져오기")});
    restore_ = Choice(1, 0, "restoreWindows", tr("HC를 다시 켤 때(&R)"), {tr("모든 창 그대로"), tr("창 하나로")});
    limit_ = Choice(1, 3, "closedLimit", tr("닫은 워크스페이스 기억(&K)"), {tr("기억하지 않음")});
    limit_->setItemData(0, 0);
    for (int Count : {5, 10, 20}) limit_->addItem(tr("%1개").arg(Count), Count);

    auto* Line = new QHBoxLayout;
    remember_ = new fm::ui::Switch;
    remember_->setObjectName("hc.settings.workspace.rememberPosition");
    Line->addWidget(Label(tr("분리한 창의 크기와 자리를 워크스페이스마다 기억(&P)"), remember_), 1);
    Line->addWidget(remember_);
    connect(remember_, &QCheckBox::toggled, this, &MultiWindowCard::edited);
    auto* Explained = new QVBoxLayout;
    Explained->setSpacing(4);
    Explained->addLayout(Line);
    auto* Help = new TextLabel(tr("분리한 창을 X로 닫으면 워크스페이스도 닫힙니다. 창만 없애려면 다시 합치기를 쓰세요."), 12, Ink::Faint);
    Help->setWordWrap(true);
    Explained->addWidget(Help);
    Rows->addLayout(Explained);
}

void MultiWindowCard::Load(const hc::workspace::Settings& Values)
{
    const QSignalBlocker Block(this);
    newWindow_->setCurrentIndex(Values.newWindow_);
    bringHere_->setCurrentIndex(Values.bringHere_);
    restore_->setCurrentIndex(!Values.restoreWindows_);
    limit_->setCurrentIndex(limit_->findData(Values.closedLimit_));
    remember_->setChecked(Values.rememberPosition_);
}

void MultiWindowCard::Store(hc::workspace::Settings& Values) const
{
    Values.newWindow_ = newWindow_->currentIndex() == 1;
    Values.bringHere_ = bringHere_->currentIndex() == 1;
    Values.restoreWindows_ = restore_->currentIndex() == 0;
    Values.closedLimit_ = limit_->currentData().toInt();
    Values.rememberPosition_ = remember_->isChecked();
}
}
