#include "stdafx.h"
#include "windowClose.hpp"

/// 모듈

/// UIs
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHBoxLayout>
#include <QScrollArea>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
CWindowCloseDialog::CWindowCloseDialog(const Entry& Value, const QList<RunningItem>& Items, QWidget* Parent)
    : QDialog(Parent)
{
    setObjectName("hc.workspace.windowClose");
    auto* Body = new QVBoxLayout(this);
    Body->setSpacing(16);
    QList<QWidget*> Rows;
    for (int Index = 0; Index < Items.size(); ++Index) {
        const auto& Item = Items[Index];
        Line Row{};
        if (Item.canSave_) {
            Row.save_ = new SmallButton({});
            Row.save_->setObjectName(QStringLiteral("hc.workspace.save.%1").arg(Index));
            Row.save_->setAccessibleName(tr("%1 저장").arg(Item.title_));
            Row.save_->setAutoDefault(false);
            connect(Row.save_, &QPushButton::clicked, this, [this, Index] {
                lines_[Index].pending_ = true;
                refresh();
                emit saveRequested(Index);
            });
        }
        Row.row_ = confirm::ItemRow(Item, Row.save_, &Row.detail_);
        Rows.append(Row.row_);
        lines_.append(Row);
    }
    list_ = confirm::Rows(Rows);
    Body->addWidget(list_);
    Body->addWidget(confirm::Note(tr("계속 쓰려면 창만 없애고 다시 합칠 수 있습니다. 파일은 지우지 않습니다.")));
    auto* Footer = FrameDialog(this, Mark::Warn, tr("‘%1’ 창을 닫을까요?").arg(Value.name_),
        tr("워크스페이스도 함께 닫힙니다 · 패널 %1 · 탭 %2").arg(Value.panels_.size()).arg(Value.TabCount()));
    merge_ = new QPushButton(tr("다시 합치기(&M)"));
    cancel_ = new QPushButton(tr("취소(&C)"));
    close_ = new QPushButton;
    close_->setObjectName("hc.workspace.close.accept");
    for (auto* Button : {merge_, cancel_, close_}) {
        Button->setAutoDefault(false);
        Footer->addWidget(Button);
    }
    cancel_->setDefault(true);
    connect(merge_, &QPushButton::clicked, this, [this] { done(Merge); });
    connect(cancel_, &QPushButton::clicked, this, &QDialog::reject);
    connect(close_, &QPushButton::clicked, this, &QDialog::accept);
    refresh();
    cancel_->setFocus();
}

void CWindowCloseDialog::SaveFinished(int Index, bool Ok, const QString& Error)
{
    if (Index < 0 || Index >= lines_.size()) return;
    auto& Row = lines_[Index];
    // 묻는 동안 셸이나 작업이 스스로 끝나기도 한다.
    if (Row.row_->isHidden() || (!Ok && !Row.pending_)) return;
    Row.pending_ = false;
    if (Ok) Row.row_->hide();
    else {
        Row.detail_->SetInk(Ink::Danger);
        Row.detail_->setText(Error.isEmpty() ? tr("저장하지 못했습니다. 다시 시도하세요.") : Error);
    }
    refresh();
    if (Ok) cancel_->setFocus();
    else Row.save_->setFocus();
}

void CWindowCloseDialog::refresh()
{
    int Remaining = 0, Height = 0;
    bool Pending = false, Assigned = false;
    for (const auto& Row : lines_) {
        if (Row.row_->isHidden()) continue;
        ++Remaining;
        Height += Row.row_->height();
        if (!Row.save_) continue;
        Pending |= Row.pending_;
        Row.save_->setEnabled(!Row.pending_);
        // 같은 글쇠가 겹치지 않게 아직 저장하지 않은 첫 줄에만 준다.
        Row.save_->setText(Row.pending_ ? tr("저장 중…") : std::exchange(Assigned, true) ? tr("저장") : tr("저장(&S)"));
    }
    if (auto* Scroll = list_->findChild<QScrollArea*>()) Scroll->setFixedHeight(qMin(Height, Scroll->height()));
    list_->setVisible(Remaining > 0);
    merge_->setEnabled(!Pending);
    close_->setEnabled(!Pending);
    close_->setText(Remaining ? tr("버리고 닫기(&D)") : tr("닫기(&D)"));
    fm::style::setButtonRole(close_, Remaining ? fm::style::ButtonRole::Danger : fm::style::ButtonRole::Primary);
    confirm::Finish(this);
}
}
