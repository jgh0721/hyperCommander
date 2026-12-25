#include "stdafx.h"
#include "dlgRecycle.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/cmnHCUtils.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmwidgets/Banner.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogWidgets.h>
#include <fmwidgets/WrapCheckBox.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QRadioButton>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui {
namespace {
QString sizeText(quint64 Bytes) { return GetFormattedSizeText(qint64(Bytes), static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(false))); }

QLabel* text(const QString& Value, QWidget* Parent, bool Secondary = false)
{
    auto* Label = new QLabel(Value, Parent); Label->setTextFormat(Qt::PlainText); Label->setWordWrap(true);
    if (Secondary) Label->setForegroundRole(QPalette::PlaceholderText);
    return Label;
}

fm::ui::FileSummaryList* summary(const QList<RecycleEntry>& Entries, int Count, QWidget* Parent)
{
    auto* List = new fm::ui::FileSummaryList(Parent); List->setObjectName("hc.recycle.entries");
    QList<fm::ui::FileSummaryList::Item> Items; QStringList Names;
    for (const auto& Entry : Entries) {
        fm::ui::FileSummaryList::Item Item{Entry.name_, Entry.size_}; Item.isDir = Entry.directory_; Item.icon = Entry.icon_;
        Items.append(Item); Names.append(Entry.name_);
    }
    // 보이는 줄만 이름을 받는다. 나머지는 "… 외 N개" 로 센다.
    while (Items.size() < Count) Items.append({QString{}, QString{}});
    List->setItems(Items); List->setMaxVisibleRows(FileOperationSummaryRows); List->setAccessibleName(Names.join(QStringLiteral(", ")));
    return List;
}

fm::ui::Banner* note(fm::ui::Banner::Tone Tone, const QString& Text, QWidget* Parent)
{
    const auto Glyph = Tone == fm::ui::Banner::Ok ? fm::ui::glyph::Check : Tone == fm::ui::Banner::Info ? fm::ui::glyph::Info : fm::ui::glyph::Warning;
    auto* Item = new fm::ui::Banner(Tone, Glyph, Text.toHtmlEscaped(), Parent); Item->setAccessibleName(Text);
    return Item;
}
}

QString RecycleTotals::Text() const
{
    QStringList Parts;
    if (files_) Parts.append(QObject::tr("파일 %1개").arg(files_));
    if (folders_) Parts.append(QObject::tr("폴더 %1개").arg(folders_));
    if (Parts.isEmpty()) return QObject::tr("비어 있음");
    Parts.append(sizeText(bytes_));
    return Parts.join(QStringLiteral(" · "));
}

void FillRecycleConflicts(QComboBox* Box, const QString& Current)
{
    Box->addItem(QObject::tr("매번 묻기"), "ask");
    Box->addItem(QObject::tr("둘 다 남기기"), "keepBoth");
    Box->addItem(QObject::tr("덮어쓰기"), "replace");
    Box->addItem(QObject::tr("건너뛰기"), "skip");
    Box->setCurrentIndex(qMax(0, Box->findData(Current)));
}

RecycleRestoreDialog::RecycleRestoreDialog(const Request& Value, QWidget* Parent)
    : DialogShell(tr("%1개를 모두 복원할까요?").arg(Value.totals_.Items() - Value.unknown_), Parent)
{
    setObjectName("hc.dialog.recycleRestoreAll");
    SetSummary(Value.place_ + QStringLiteral(" · ") + Value.totals_.Text());
    CancelButton()->setText(tr("취소(&C)"));
    AcceptButton()->setText(tr("모두 복원(&R)")); AcceptButton()->setRole(fm::ui::Button::Primary);
    EnableCompactLayout(560);
    BodyLayout()->addWidget(text(tr("삭제한 항목을 저마다 원래 위치로 되돌립니다."), this));
    if (const int Kept = Value.totals_.Items() - Value.unknown_ - Value.missingFolders_)
        BodyLayout()->addWidget(note(fm::ui::Banner::Ok, tr("%1개는 원래 폴더가 그대로 있습니다.").arg(Kept), this));
    if (Value.missingFolders_) BodyLayout()->addWidget(note(fm::ui::Banner::Info, tr("%1개는 원래 폴더가 없어 새로 만듭니다.").arg(Value.missingFolders_), this));
    if (Value.unknown_) BodyLayout()->addWidget(note(fm::ui::Banner::Warn, tr("%1개는 원래 위치를 알 수 없어 휴지통에 그대로 둡니다.").arg(Value.unknown_), this));
    auto* Row = new QHBoxLayout; Row->setSpacing(12);
    conflict_ = new QComboBox(this); conflict_->setObjectName("hc.recycle.conflict"); FillRecycleConflicts(conflict_, Value.conflict_);
    auto* Label = new QLabel(tr("같은 이름이 있으면(&E)"), this); Label->setBuddy(conflict_); conflict_->setAccessibleName(tr("같은 이름이 있으면"));
    Row->addWidget(Label); Row->addWidget(conflict_, 1); BodyLayout()->addLayout(Row);
    BodyLayout()->addStretch(); FitToContents();
    SetAcceptEnabled(Value.totals_.Items() > Value.unknown_);
    AcceptButton()->setFocus(Qt::OtherFocusReason);
}

QString RecycleRestoreDialog::Conflict() const { return conflict_->currentData().toString(); }

RecyclePurgeDialog::RecyclePurgeDialog(const Request& Value, QWidget* Parent) : DialogShell(tr("영구 삭제"), Parent)
{
    setObjectName("hc.dialog.recyclePurge");
    SetSummary(tr("%1개 항목 · %2").arg(Value.count_).arg(Value.place_));
    CancelButton()->setText(tr("취소(&C)"));
    AcceptButton()->setText(tr("영구 삭제(&D)")); AcceptButton()->setRole(fm::ui::Button::Danger);
    EnableCompactLayout(560);
    BodyLayout()->addWidget(summary(Value.entries_, Value.count_, this));
    if (!Value.original_.isEmpty()) {
        auto* Row = new QHBoxLayout; Row->setSpacing(12);
        Row->addWidget(text(tr("원래 위치"), this, true), 0, Qt::AlignTop);
        auto* Path = text(Value.original_, this); Path->setTextInteractionFlags(Qt::TextSelectableByMouse); Row->addWidget(Path, 1);
        BodyLayout()->addLayout(Row);
    }
    BodyLayout()->addWidget(note(fm::ui::Banner::Warn, Value.others_ ? tr("다른 사용자가 지운 항목입니다. 영구 삭제하면 그 사용자도 복원할 수 없습니다.")
        : Value.inside_ ? tr("이미 휴지통에 있는 폴더의 내용이라 다시 복원할 수 없습니다.") : tr("이미 휴지통에 있는 항목이라 다시 복원할 수 없습니다."), this));
    BodyLayout()->addStretch(); FitToContents();
    AcceptButton()->setFocus(Qt::OtherFocusReason);
}

RecycleEmptyDialog::RecycleEmptyDialog(const Request& Value, QWidget* Parent)
    : DialogShell(Value.drive_.isEmpty() ? tr("휴지통을 비울까요?") : tr("%1 휴지통을 비울까요?").arg(Value.drive_), Parent)
{
    setObjectName("hc.dialog.recycleEmpty");
    CancelButton()->setText(tr("취소(&C)"));
    AcceptButton()->setText(tr("휴지통 비우기(&B)")); AcceptButton()->setRole(fm::ui::Button::Danger);
    EnableCompactLayout(560);
    const auto Choice = [this](const QString& Label, const RecycleTotals& Totals, const QString& Id) {
        auto* Row = new QHBoxLayout; Row->setSpacing(12);
        auto* Button = new QRadioButton(Label, this); Button->setObjectName(Id); Button->setAccessibleDescription(Totals.Text());
        Row->addWidget(Button); Row->addStretch(); Row->addWidget(text(Totals.Text(), this, true)); BodyLayout()->addLayout(Row);
        return Button;
    };
    auto* Here = Value.drive_.isEmpty() ? nullptr : Choice(tr("이 드라이브만(&I)"), Value.here_, "hc.recycle.emptyHere");
    all_ = Choice(tr("모든 드라이브(&L)"), Value.all_, "hc.recycle.emptyAll");
    (Value.everywhere_ || !Here ? all_ : Here)->setChecked(true);
    BodyLayout()->addWidget(note(fm::ui::Banner::Warn, tr("비우면 복원할 수 없습니다. 다른 사용자의 항목은 지우지 않습니다."), this));
    if (Value.unreadable_) BodyLayout()->addWidget(note(fm::ui::Banner::Info, tr("드라이브 %1개의 휴지통은 읽지 못해 셈에 넣지 않았습니다.").arg(Value.unreadable_), this));
    const auto Update = [this, Value] {
        const auto& Totals = all_->isChecked() ? Value.all_ : Value.here_;
        SetTitle(all_->isChecked() ? tr("모든 드라이브의 휴지통을 비울까요?") : tr("%1 휴지통을 비울까요?").arg(Value.drive_));
        SetSummary(Totals.Text()); SetAcceptEnabled(Totals.Items() > 0);
    };
    connect(all_, &QRadioButton::toggled, this, Update); Update();
    BodyLayout()->addStretch(); FitToContents();
    AcceptButton()->setFocus(Qt::OtherFocusReason);
}

bool RecycleEmptyDialog::Everywhere() const { return all_->isChecked(); }

RecycleSendDialog::RecycleSendDialog(const Request& Value, QWidget* Parent) : DialogShell(tr("휴지통으로 이동"), Parent)
{
    setObjectName("hc.dialog.recycleSend");
    SetSummary(tr("%1개 항목 · %2").arg(Value.count_).arg(Value.source_));
    CancelButton()->setText(tr("취소(&C)"));
    AcceptButton()->setText(tr("휴지통으로(&D)")); AcceptButton()->setRole(fm::ui::Button::Primary);
    EnableCompactLayout(560);
    BodyLayout()->addWidget(summary(Value.entries_, Value.count_, this));
    auto* Row = new QHBoxLayout; Row->setSpacing(12);
    Row->addWidget(text(tr("보관하는 곳"), this, true), 0, Qt::AlignTop);
    auto* Column = new QVBoxLayout; Column->setSpacing(4);
    auto* Place = text(tr("%1 휴지통").arg(Value.drive_), this); auto Font = Place->font(); Font.setBold(true); Place->setFont(Font); Column->addWidget(Place);
    Column->addWidget(text(Value.visible_ ? tr("항목이 있던 드라이브의 휴지통에 보관합니다.")
        : tr("항목이 있던 드라이브의 휴지통에 보관합니다. 지금 보이는 %1 목록에는 나타나지 않습니다.").arg(Value.shown_), this, true));
    Row->addLayout(Column, 1); BodyLayout()->addLayout(Row);
    readOnly_ = new fm::ui::WrapCheckBox(tr("읽기 전용 파일도 묻지 않고 이동(&O)"), this); readOnly_->setObjectName("hc.recycle.readonly");
    BodyLayout()->addWidget(readOnly_);
    BodyLayout()->addWidget(note(fm::ui::Banner::Ok, tr("나중에 원래 위치로 복원할 수 있습니다."), this));
    BodyLayout()->addStretch(); FitToContents();
    AcceptButton()->setFocus(Qt::OtherFocusReason);
}

bool RecycleSendDialog::AllowReadOnly() const { return readOnly_->isChecked(); }

} // namespace hc::ui
