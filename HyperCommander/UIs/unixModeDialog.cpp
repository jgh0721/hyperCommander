#include "stdafx.h"
#include "unixModeDialog.hpp"

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>

/// 플랫폼/프레임워크 헤더파일
#include <QCheckBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QTimer>
#include <QtConcurrentRun>

namespace hc::ui
{
    namespace
    {
        // 화면 순서: 소유자 · 그룹 · 그 밖의 사용자의 읽기 · 쓰기 · 실행, 그다음 특수 권한 셋.
        constexpr quint32 Bits[12]{0400, 0200, 0100, 040, 020, 010, 04, 02, 01, 04000, 02000, 01000};
        QString octalText(quint32 Mode) { return QString("%1").arg(Mode & 07777, Mode & 07000 ? 4 : 3, 8, QLatin1Char('0')); }
    }

    QString UnixModeDialog::Letters(quint32 Mode)
    {
        QString Text;
        for (int At = 0; At < 9; ++At) Text += Mode & Bits[At] ? QLatin1Char("rwx"[At % 3]) : QLatin1Char('-');
        const auto Special = [&](quint32 Bit, int At, char On, char Off) {
            if (Mode & Bit) Text[At] = QLatin1Char(Mode & Bits[At] ? On : Off);
        };
        Special(04000, 2, 's', 'S'); Special(02000, 5, 's', 'S'); Special(01000, 8, 't', 'T');
        return Text;
    }

    UnixModeDialog::UnixModeDialog(QList<Target> Targets, const QString& Where, Setter Apply, const QString& ReadOnly, QWidget* Parent)
        : DialogShell(tr("속성 변경"), Parent), targets_(std::move(Targets)), apply_(std::move(Apply)), timer_(new QTimer(this)),
          progress_(std::make_shared<Progress>())
    {
        setObjectName("hc.unixMode");
        const auto Folders = std::count_if(targets_.begin(), targets_.end(), [](const auto& Item) { return Item.entry_.directory_; });
        if (targets_.size() == 1) SetSummary(tr("%1 · %2 1개").arg(targets_.front().name_, Folders ? tr("폴더") : tr("파일")));
        else SetSummary(tr("%1개 항목 선택 · 파일 %2개, 폴더 %3개").arg(targets_.size()).arg(targets_.size() - Folders).arg(Folders));

        const auto Plain = [this](const QString& Text, const char* Name = nullptr) {
            auto* Label = new QLabel(this);
            Label->setTextFormat(Qt::PlainText);
            Label->setText(Text);
            if (Name) Label->setObjectName(Name);
            return Label;
        };
        auto* Grid = new QGridLayout;
        Grid->setHorizontalSpacing(24);
        Grid->setVerticalSpacing(8);
        Grid->setColumnStretch(4, 1);
        Grid->addWidget(Plain(tr("위치")), 0, 0);
        auto* Place = Plain(Where, "hc.unixMode.where");
        Place->setWordWrap(true);
        Place->setTextInteractionFlags(Qt::TextSelectableByMouse);
        Grid->addWidget(Place, 0, 1, 1, 4);
        Grid->addWidget(Plain(tr("현재 권한")), 1, 0);
        current_ = Plain({}, "hc.unixMode.current");
        Grid->addWidget(current_, 1, 1, 1, 4);
        const QStringList Rows{tr("소유자"), tr("그룹"), tr("그 밖의 사용자"), tr("특수 권한")}, Columns{tr("읽기"), tr("쓰기"), tr("실행")},
            Special{"setuid", "setgid", "sticky"};
        for (int Row = 0; Row < 4; ++Row) {
            Grid->addWidget(Plain(Rows[Row]), Row + 2, 0);
            for (int Column = 0; Column < 3; ++Column) {
                const int At = Row * 3 + Column;
                auto* Box = bits_[At] = new QCheckBox(Row == 3 ? Special[Column] : Columns[Column], this);
                Box->setObjectName(QString("hc.unixMode.bit%1").arg(Bits[At], 0, 8));
                Box->setAccessibleName(Rows[Row] + ' ' + Box->text());
                connect(Box, &QCheckBox::checkStateChanged, this, [this] { if (!syncing_) fromChecks(); });
                Grid->addWidget(Box, Row + 2, Column + 1);
            }
        }
        auto* Number = Plain(tr("숫자(8진수)"));
        octal_ = new QLineEdit(this);
        octal_->setObjectName("hc.unixMode.octal");
        octal_->setAccessibleName(tr("숫자(8진수)"));
        octal_->setMaxLength(4);
        octal_->setFixedWidth(96);
        Number->setBuddy(octal_);
        connect(octal_, &QLineEdit::textEdited, this, [this] { fromOctal(); });
        Grid->addWidget(Number, 6, 0);
        Grid->addWidget(octal_, 6, 1, 1, 4, Qt::AlignLeft);
        BodyLayout()->addLayout(Grid);
        if (targets_.size() > 1) {
            auto* Note = Plain(tr("항목마다 다른 권한은 가운데 표시로 보이며, 그대로 두면 바꾸지 않습니다."));
            Note->setWordWrap(true);
            BodyLayout()->addWidget(Note);
        }
        BodyLayout()->addStretch();

        quint32 Any = 0, All = 07777;
        bool Known = !targets_.isEmpty();
        for (const auto& Item : std::as_const(targets_)) {
            Known &= Item.mode_.has_value();
            Any |= Item.mode_.value_or(0);
            All &= Item.mode_.value_or(0);
        }
        syncing_ = true;
        for (int At = 0; At < 12; ++At) {
            const bool Mixed = Known && (Any & Bits[At]) && !(All & Bits[At]);
            bits_[At]->setTristate(Mixed);
            bits_[At]->setCheckState(!Known ? Qt::Unchecked : Mixed ? Qt::PartiallyChecked : Any & Bits[At] ? Qt::Checked : Qt::Unchecked);
        }
        syncing_ = false;
        const bool Same = Known && (Any & 07777) == All;
        current_->setText(!Known ? tr("서버가 알려 주지 않음") : Same ? tr("%1 (%2)").arg(Letters(All), octalText(All)) : tr("항목마다 다름"));
        if (Same) octal_->setText(octalText(All));
        AcceptButton()->setText(tr("적용"));
        const bool Editable = Known && apply_;
        for (auto* Box : bits_) Box->setEnabled(Editable);
        octal_->setEnabled(Editable);
        if (!Editable) {
            AcceptButton()->hide();
            CancelButton()->setText(tr("닫기"));
            SetMessage(Known ? ReadOnly : tr("서버가 권한을 알려 주지 않아 바꿀 수 없습니다."));
        } else SetInitialInput(octal_);
        connect(timer_, &QTimer::timeout, this, [this] {
            SetMessage(tr("바꾸는 중 %1 / %2").arg(progress_->done_.load()).arg(targets_.size()));
        });
        EnableCompactLayout(520);
        sync();
        FitToContents();
    }
    UnixModeDialog::~UnixModeDialog() { progress_->stop_.request_stop(); }

    std::pair<quint32, quint32> UnixModeDialog::masks() const
    {
        quint32 On = 0, Off = 0;
        for (int At = 0; At < 12; ++At) {
            if (bits_[At]->checkState() == Qt::Checked) On |= Bits[At];
            else if (bits_[At]->checkState() == Qt::Unchecked) Off |= Bits[At];
        }
        return {On, Off};
    }
    void UnixModeDialog::fromChecks()
    {
        const auto [On, Off] = masks();
        octal_->setText((On | Off) == 07777 ? octalText(On) : QString());
        sync();
    }
    void UnixModeDialog::fromOctal()
    {
        static const QRegularExpression Form("^[0-7]{3,4}$");
        if (Form.match(octal_->text()).hasMatch()) {
            const auto Mode = octal_->text().toUInt(nullptr, 8);
            syncing_ = true;
            for (int At = 0; At < 12; ++At) {
                // 세 자리만 적으면 특수 권한은 있던 대로 둔다.
                if (At >= 9 && octal_->text().size() == 3) continue;
                bits_[At]->setCheckState(Mode & Bits[At] ? Qt::Checked : Qt::Unchecked);
            }
            syncing_ = false;
        }
        sync();
    }
    void UnixModeDialog::sync()
    {
        if (!AcceptButton()->isVisibleTo(this)) return;
        static const QRegularExpression Form("^[0-7]{3,4}$");
        const bool Valid = octal_->text().isEmpty() || Form.match(octal_->text()).hasMatch();
        const auto [On, Off] = masks();
        const bool Different = std::any_of(targets_.begin(), targets_.end(), [&](const auto& Item) {
            const auto Old = Item.mode_.value_or(0) & 07777;
            return ((Old | On) & ~Off) != Old;
        });
        if (!busy_) SetMessage(Valid ? QString() : tr("0부터 7까지의 숫자 3자리 또는 4자리를 입력하세요."), !Valid);
        SetAcceptEnabled(!busy_ && Valid && Different);
    }
    void UnixModeDialog::accept()
    {
        if (busy_ || !apply_ || !AcceptButton()->isEnabled()) return;
        busy_ = true;
        for (auto* Box : bits_) Box->setEnabled(false);
        octal_->setEnabled(false);
        CancelButton()->setText(tr("작업 중단"));
        progress_ = std::make_shared<Progress>();
        timer_->start(200);
        sync();
        auto* Watcher = new QFutureWatcher<Outcome>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher] { Watcher->deleteLater(); finish(Watcher->result()); });
        const auto [On, Off] = masks();
        Watcher->setFuture(QtConcurrent::run([Targets = targets_, Apply = apply_, State = progress_, On, Off] {
            Outcome Result;
            for (const auto& Item : Targets) {
                if (State->stop_.stop_requested()) { Result.stopped_ = true; break; }
                const auto Old = Item.mode_.value_or(0) & 07777, Next = (Old | On) & ~Off;
                if (Next != Old) {
                    const auto Error = Apply(Item.entry_, Next, State->stop_.get_token());
                    if (Error.isEmpty()) ++Result.changed_;
                    else if (Result.errors_.size() < 10) Result.errors_.append(tr("%1: %2").arg(Item.name_, Error));
                }
                ++State->done_;
            }
            return Result;
        }));
    }
    void UnixModeDialog::finish(const Outcome& Result)
    {
        timer_->stop();
        busy_ = false;
        changed_ |= Result.changed_ > 0;
        // 작업하는 동안 적용 단추를 껐으므로, 단추 상태를 보는 DialogShell::accept로는 닫히지 않는다.
        if (Result.errors_.isEmpty() && !Result.stopped_) { QDialog::accept(); return; }
        // 이미 바꾼 항목이 있을 수 있어 처음 값과의 비교가 맞지 않는다. 다시 열어 확인하게 한다.
        AcceptButton()->hide();
        CancelButton()->setText(tr("닫기"));
        SetMessage(Result.stopped_ ? tr("중단했습니다. 이미 바꾼 %1개는 그대로 둡니다.").arg(Result.changed_)
            : tr("바꾸지 못한 항목이 있습니다. ") + Result.errors_.join('\n'), !Result.errors_.isEmpty());
        FitToContents();
    }
    void UnixModeDialog::reject()
    {
        if (busy_) { progress_->stop_.request_stop(); SetMessage(tr("중단 요청 중입니다. 이미 반영한 변경은 유지됩니다.")); return; }
        DialogShell::reject();
    }
}
