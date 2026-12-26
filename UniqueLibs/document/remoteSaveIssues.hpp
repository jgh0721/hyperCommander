#pragma once

/// 모듈
#include "remoteDocument.hpp"

/// 고유 라이브러리
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/errorPresentation.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <fmwidgets/DialogCards.h>
#include <fmwidgets/Button.h>
#include <fmstyle/StylePaint.h>
#include <QDateTime>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>

namespace hc::document
{
    // 이 대화상자는 저장 방식만 고른다. 편집 내용과 변경 표시는 원래 문서가 관리한다.
    enum class RemoteChoice { Cancel, Replace, Compare, Local, Rename };

    inline QDialog *SaveIssue(QWidget *Owner, const RemoteDocument &Doc, const storage::Error &Failure,
                              const std::optional<storage::EntrySnapshot> &Current, bool CanMerge,
                              std::function<void(RemoteChoice)> Chosen)
    {
        using namespace fm::style;
        const bool Conflict = Failure.category_ == storage::ErrorCategory::StaleRevision;
        const auto Code = QString::fromStdString(Failure.code_);
        const bool Denied = Failure.category_ == storage::ErrorCategory::AccessDenied &&
            Code != "host.changed" && !Code.startsWith("profile.") && !Code.startsWith("auth.");
        auto *Dialog = new QDialog(Owner->window());
        Dialog->setAttribute(Qt::WA_DeleteOnClose);
        Dialog->setObjectName(Conflict ? "remoteConflict" : Denied ? "remotePermission" : "remoteFailure");
        const auto Place = Doc.server_.peer_ ? Doc.name_ : QObject::tr("서버");
        Dialog->setWindowTitle(Conflict ? QObject::tr("그사이 %1의 파일이 바뀌었습니다").arg(Place)
            : Denied ? QObject::tr("이 파일을 저장할 권한이 없습니다")
            : QObject::tr("%1에 저장하지 못했습니다").arg(Place));
        auto *Rows = new QVBoxLayout(Dialog);
        Rows->setSpacing(Conflict ? 16 : 12);
        auto Label = [](QString Text) {
            auto *Value = new QLabel;
            Value->setTextFormat(Qt::PlainText);
            Value->setText(Text);
            Value->setWordWrap(true);
            return Value;
        };
        const auto &Entry = Current ? *Current : Doc.entry_;
        const auto Hint = [&](const char *Key) {
            const auto It = Entry.hints_.find(Key);
            return It == Entry.hints_.end() ? QString() : QString::fromStdString(It->second);
        };
        const auto User = Hint("owner").isEmpty() ? QObject::tr("알 수 없음") : Hint("owner");
        Rows->addWidget(Label(Conflict ? QObject::tr("지금 저장하면 다른 사람이 바꾼 내용이 사라집니다.")
            : Denied && Doc.server_.peer_ ? QObject::tr("%1에서 이 파일을 읽을 수만 있습니다.").arg(Place)
            : Denied ? QObject::tr("%1 사용자는 이 파일을 읽을 수만 있습니다. 소유자는 %2입니다.").arg(Doc.user_, User)
            : hc::ui::DescribeDocumentError(Code).Summary()));
        if (Conflict) {
            auto *Card = new fm::ui::Card;
            Rows->addWidget(Card);
            auto *Grid = new QGridLayout(Card);
            Grid->setContentsMargins(1, 1, 1, 1);
            Grid->setSpacing(0);
            const auto Cell = [&](QString Text, int Row, int Column) {
                auto *Value = Label(Text);
                Value->setContentsMargins(16, 4, 8, 4);
                if (Row && !Column) {
                    auto Font = Value->font();
                    Font.setBold(true);
                    Value->setFont(Font);
                }
                if (!Row) {
                    auto Palette = Value->palette();
                    Palette.setColor(QPalette::Window, themeColorsFor(Dialog)[Token::Head]);
                    Palette.setColor(QPalette::WindowText, themeColorsFor(Dialog)[Token::Fg2]);
                    Value->setPalette(Palette);
                    Value->setAutoFillBackground(true);
                    Grid->setColumnStretch(Column, Column ? 33 : 34);
                }
                Grid->addWidget(Value, Row * 2, Column);
                Grid->setRowStretch(Row * 2, 1);
            };
            for (int Row : {1, 3}) {
                auto *Line = new QFrame;
                auto Palette = Line->palette();
                Palette.setColor(QPalette::Window, themeColorsFor(Dialog)[Row == 1 ? Token::Line : Token::Grid]);
                Line->setPalette(Palette);
                Line->setAutoFillBackground(true);
                Line->setFixedHeight(1);
                Grid->addWidget(Line, Row, 0, 1, 3);
            }
            Card->setMinimumHeight(112);
            Cell({}, 0, 0);
            Cell(QObject::tr("파일을 열 때"), 0, 1);
            Cell(QObject::tr("지금 %1").arg(Place), 0, 2);
            Cell(QObject::tr("크기"), 1, 0);
            Cell(QObject::tr("수정한 시각"), 2, 0);
            const auto Facts = [&](int Column, const storage::EntrySnapshot *File) {
                Cell(File ? QLocale().formattedDataSize(File->size_, 2, QLocale::DataSizeTraditionalFormat).replace("kB", "KB") : "—", 1, Column);
                Cell(File && File->modifiedUtcMs_ ? QDateTime::fromMSecsSinceEpoch(File->modifiedUtcMs_).toString("MM-dd HH:mm") : "—", 2, Column);
            };
            Facts(1, &Doc.entry_);
            Facts(2, Current ? &Entry : nullptr);
        } else if (Denied) {
            bool Known = false;
            const auto Bits = Hint("posix.mode").toInt(&Known);
            QString Mode = "-";
            for (int I = 0; I < 9; ++I) Mode += QLatin1Char(Bits & (0400 >> I) ? "rwx"[I % 3] : '-');
            auto *Card = new fm::ui::Card;
            auto *Facts = new QGridLayout(Card);
            Card->setMinimumHeight(86);
            Facts->setContentsMargins(16, 16, 16, 16);
            Facts->setHorizontalSpacing(16);
            Facts->setVerticalSpacing(6);
            Facts->setColumnMinimumWidth(0, 96);
            Facts->setColumnStretch(1, 1);
            const auto Add = [&](int Row, QString Name, QString Value) {
                auto *Key = Label(Name);
                auto Palette = Key->palette();
                Palette.setColor(QPalette::WindowText, themeColorsFor(Dialog)[Token::Fg2]);
                Key->setPalette(Palette);
                Facts->addWidget(Key, Row, 0);
                auto *Content = Label(Value);
                if (!Row) Content->setFont(fm::style::monoFontDelta(2));
                Facts->addWidget(Content, Row, 1);
            };
            Add(0, QObject::tr("권한"), Doc.server_.peer_ ? QObject::tr("읽기 전용") : Known ? Mode : "—");
            Add(1, QObject::tr("소유자"), User);
            Rows->addWidget(Card);
        }
        if (!Conflict) {
            auto *Details = new fm::ui::Button(QObject::tr("세부 정보 ▸"));
            Details->setRole(fm::ui::Button::Link);
            Details->setAutoDefault(false);
            Details->setCheckable(true);
            Rows->addWidget(Details, 0, Qt::AlignLeft);
            auto *Info = Label(Code);
            Rows->addWidget(Info);
            Info->hide();
            QObject::connect(Details, &QPushButton::toggled, Info, &QWidget::setVisible);
        }
        const auto Path = Doc.name_ + " · " + Doc.display_;
        const auto Caption = Dialog->fontMetrics().elidedText(Path, Qt::ElideMiddle, 510);
        if (Caption != Path) Dialog->setToolTip(Path);
        auto *Footer = hc::ui::ApplyDialogFrame(Dialog, hc::ui::DialogFrameOptions{
            {}, Caption, Conflict ? fm::ui::glyph::Glyph::Warning : fm::ui::glyph::Glyph::Lock, true, true, false});
        const auto Button = [&](QString Text, QString Name, RemoteChoice Choice, bool Primary = false) {
            auto *B = new QPushButton(Text);
            B->setObjectName(Name);
            B->setAutoDefault(Primary);
            B->setDefault(Primary);
            if (Choice == RemoteChoice::Replace) Footer->insertWidget(0, B);
            else hc::ui::MoveToFooter(Footer, B, Primary);
            QObject::connect(B, &QPushButton::clicked, Dialog, [=] {
                Dialog->accept();
                Chosen(Choice);
            });
            return B;
        };
        if (Conflict) Button(QObject::tr("덮어쓰기(&W)"), "remoteOverwrite", RemoteChoice::Replace)->setEnabled(bool(Current));
        Button(QObject::tr("취소(&C)"), "remoteCancel", RemoteChoice::Cancel);
        if (!Conflict) Button(QObject::tr("이 PC에 저장(&L)…"), "remoteSaveLocal", RemoteChoice::Local);
        Button(QObject::tr("다른 이름으로(&N)…"), "remoteRename", RemoteChoice::Rename, !Conflict);
        if (Conflict) Button(QObject::tr("비교해서 합치기(&M)"), "remoteMerge", RemoteChoice::Compare, true)->setEnabled(Current && CanMerge);
        Dialog->resize(640, 324);
        Dialog->open();
        return Dialog;
    }
}
