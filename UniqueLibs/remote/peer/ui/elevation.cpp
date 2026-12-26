#include "stdafx.h"
#include "elevation.hpp"
#include "shared.hpp"
#include "commonLibs/remote/admin/confirmation.hpp"
#include "commonLibs/remote/client/client.hpp"

namespace hc::remote::peer::ui
{
namespace
{
QString caption(const Plan& P, const admin::Item& I)
{
    QStringList Names{QObject::tr("복사"), QObject::tr("삭제"), QObject::tr("휴지통으로 이동"), QObject::tr("이름 변경"),
        QObject::tr("폴더 만들기"), QObject::tr("파일 만들기"), QObject::tr("권한 변경"), QObject::tr("권한 복원"), QObject::tr("속성 변경")};
    QString Name = I.options_ & 4 ? QObject::tr("이동") : Names.value(P.job_.action_);
    auto Path = [&](int Index, const QStringList& Parts) {
        if (Parts.isEmpty()) return QString();
        auto Root = P.roots_.value(Index);
        if (Root.isEmpty()) return QString();
        return QDir::toNativeSeparators(QDir(Root).filePath(Parts.join('/')));
    };
    QString Source = Path(I.sourceRoot_, I.source_), Target = Path(I.targetRoot_, I.target_);
    if (Name.isEmpty() || (I.source_.isEmpty() != Source.isEmpty()) || (I.target_.isEmpty() != Target.isEmpty())) return {};
    auto Text = Name + " · " + Source + (!Source.isEmpty() && !Target.isEmpty() ? " → " : "") + Target;
    if (I.options_ & 1) Text += QObject::tr(" · 하위 포함");
    if (I.options_ & 2) Text += QObject::tr(" · 덮어쓰기");
    return Text;
}

QLabel* notice(QVBoxLayout* Rows, QString Text)
{
    auto* L = label(Text, 12, Token::Fg2);
    L->setContentsMargins(16, 8, 16, 8);
    L->setWordWrap(true);
    L->setAutoFillBackground(true);
    auto Palette = L->palette();
    Palette.setColor(QPalette::Window, fm::style::themeColorsFor(L)[Token::Alt]);
    L->setPalette(Palette);
    L->setMinimumHeight(32);
    Rows->addWidget(L);
    return L;
}
}

QDialog* Enroll(QWidget* Owner, Model* Host)
{
    auto* D = dialog(Owner, QObject::tr("관리자 작업 등록"));
    auto* Rows = static_cast<QVBoxLayout*>(D->layout());
    auto* Description = label(QObject::tr("아래 PC가 이 PC의 파일을 관리자 권한으로 복사 · 이동 · 삭제할 수 있게 됩니다."));
    Description->setWordWrap(true);
    Rows->addWidget(Description);
    auto* Items = new QWidget;
    auto* Checks = new QVBoxLayout(Items);
    Checks->setContentsMargins(0, 0, 0, 0);
    Checks->setSpacing(0);
    const auto Peers = Host->state_.peers_;
    QList<QCheckBox*> Choices;
    for (auto& Pc : Peers) {
        auto* Box = new QCheckBox(QString(Pc.name_).replace('&', "&&"));
        Box->setMinimumHeight(32);
        Box->setEnabled(Pc.manage_ && !Pc.admin_);
        Box->setChecked(Pc.admin_);
        if (!Pc.manage_) Box->setToolTip(QObject::tr("먼저 파일 관리를 허용하세요."));
        Checks->addWidget(Box);
        Choices << Box;
    }
    if (Peers.size() > 3) {
        auto* Scroll = new QScrollArea;
        Scroll->setFrameShape(QFrame::NoFrame);
        Scroll->setWidgetResizable(true);
        Scroll->setWidget(Items);
        Rows->addWidget(Scroll, 1);
    } else {
        Rows->addWidget(Items);
        Rows->addStretch();
    }
    notice(Rows, QObject::tr("고른 PC를 쓰는 사람은 이 PC의 Windows 폴더도 바꿀 수 있습니다. 직접 쓰는 PC만 고르세요."));
    auto* Footer = frame(D, QObject::tr("등록할 때 Windows 승인 창이 한 번 나타납니다"), glyph::Lock, 324);
    auto* Cancel = action(Footer, QObject::tr("취소(&C)"));
    auto* Ok = action(Footer, QObject::tr("등록(&O)"), true);
    auto Selected = [=] {
        QList<Access> List;
        for (qsizetype I = 0; I < Choices.size(); ++I)
            if (Choices[I]->isEnabled() && Choices[I]->isChecked()) List << Peers[I];
        return List;
    };
    Ok->setEnabled(false);
    for (auto* Box : Choices)
        QObject::connect(Box, &QCheckBox::toggled, D, [=] { Ok->setEnabled(!Selected().isEmpty()); });
    QObject::connect(Cancel, &QPushButton::clicked, D, &QDialog::reject);
    QObject::connect(Ok, &QPushButton::clicked, D, [=] {
        if (Host->install_) Host->install_(Selected());
        D->accept();
    });
    return fit(D);
}

QDialog* Missing(QWidget* Owner, const Plan& Pending, std::function<void(Choice)> Answer)
{
    auto Name = Pending.pc_.name_;
    auto* D = dialog(Owner, QObject::tr("%1에서 관리자 권한이 필요합니다").arg(Name));
    auto* Rows = static_cast<QVBoxLayout*>(D->layout());
    auto* Message = label(QObject::tr("%1에 관리자 작업이 등록되어 있지 않습니다. %1의 화면에서 승인하거나, 이 항목을 건너뛰세요.").arg(Name));
    Message->setWordWrap(true);
    Rows->addWidget(Message);
    Rows->addStretch();
    notice(Rows, QObject::tr("나머지 %1개 항목은 계속 처리할 수 있습니다.").arg(qMax<qsizetype>(0, Pending.job_.items_.size() - 1)));
    auto* Footer = frame(D, caption(Pending, Pending.job_.items_.value(0)), glyph::Lock, 264);
    auto* Local = action(Footer, QObject::tr("%1에 승인 요청(&R)").arg(QString(Name).replace('&', "&&")), false, true);
    auto* Cancel = action(Footer, QObject::tr("작업 취소(&C)"));
    auto* Skip = action(Footer, QObject::tr("건너뛰고 계속(&S)"), true);
    QObject::connect(Local, &QPushButton::clicked, D, [=] { D->done(2); });
    QObject::connect(Cancel, &QPushButton::clicked, D, &QDialog::reject);
    QObject::connect(Skip, &QPushButton::clicked, D, &QDialog::accept);
    QObject::connect(D, &QDialog::finished, D, [=](int R) {
        if (Answer) Answer(R == 2 ? Choice::Request : R == QDialog::Accepted ? Choice::Skip : Choice::Cancel);
    });
    return fit(D);
}

QDialog* Confirm(QWidget* Owner, Plan Pending, std::function<void(Plan)> Confirmed)
{
    auto Name = Pending.pc_.name_;
    auto* D = dialog(Owner, QObject::tr("%1에서 관리자 권한으로 실행할까요?").arg(Name));
    auto* Rows = static_cast<QVBoxLayout*>(D->layout());
    auto* Message = label(QObject::tr("%1에 나타날 Windows 승인 창을 이 창이 대신합니다.").arg(Name));
    Message->setWordWrap(true);
    Rows->addWidget(Message);
    auto* All = new QCheckBox(QObject::tr("이 작업의 나머지 항목에도 적용"));
    All->setChecked(true);
    All->setVisible(Pending.job_.items_.size() > 1);
    Rows->addWidget(All);
    QStringList Targets;
    bool Valid = !Pending.job_.EncodeJob().isEmpty();
    for (const auto& I : Pending.job_.items_) {
        auto Text = caption(Pending, I);
        if (Text.isEmpty()) Valid = false;
        Targets << Text;
    }
    auto First = Targets.value(0);
    if (D->fontMetrics().horizontalAdvance(First) > 460 || Targets.size() > 1) {
        auto* Details = new QPlainTextEdit;
        Details->setReadOnly(true);
        Details->setPlainText(Targets.join('\n'));
        QObject::connect(All, &QCheckBox::toggled, D, [=](bool On) { Details->setPlainText(On ? Targets.join('\n') : First); });
        Rows->addWidget(Details, 1);
    } else Rows->addStretch();
    auto* Footer = frame(D, First + QObject::tr(" · %1개 항목").arg(Pending.job_.items_.size()), glyph::Lock, 324);
    if (auto* Header = D->findChild<fm::ui::DialogHeader*>()) {
        QObject::connect(All, &QCheckBox::toggled, D, [=](bool On) {
            Header->setSubtitle(First + QObject::tr(" · %1개 항목").arg(On ? Pending.job_.items_.size() : 1));
        });
    }
    auto* Skip = action(Footer, QObject::tr("건너뛰기(&S)"), false, true);
    auto* Cancel = action(Footer, QObject::tr("작업 취소(&C)"));
    auto* Run = action(Footer, QObject::tr("관리자 권한으로 실행(&O)"), true);
    Run->setEnabled(Valid);
    if (Valid) {
        Run->setDefault(true);
        Run->setFocus(Qt::OtherFocusReason);
    }
    QObject::connect(Skip, &QPushButton::clicked, D, [=] { D->done(2); });
    QObject::connect(Cancel, &QPushButton::clicked, D, &QDialog::reject);
    QObject::connect(Run, &QPushButton::clicked, D, &QDialog::accept);
    QObject::connect(D, &QDialog::accepted, D, [=] {
        auto Fixed = Pending;
        if (!All->isChecked()) Fixed.job_.items_.resize(1);
        if (Confirmed) Confirmed(std::move(Fixed));
    });
    return fit(D);
}

static void registered(QWidget* Owner, std::shared_ptr<Client> Connection, Plan Pending, AdminResult Result)
{
    QPointer<QWidget> Window(Owner);
    auto* D = Confirm(Owner, Pending, [=](Plan Selected) {
        if (!Window) return;
        auto Submit = [=](int Mode, QByteArray Body, QByteArray Signature, std::function<void(QCborMap)> Complete) {
            auto T = Connection->Submit({"admin.approve", Selected.pc_.id_, Selected.generation_, 30000,
                {{1, Mode}, {2, Body}, {3, Signature}}});
            auto* Watch = new QFutureWatcher<Frame>(Window);
            QObject::connect(Watch, &QFutureWatcher<Frame>::finished, Window, [=] {
                auto Reply = Watch->result();
                Watch->deleteLater();
                if (Reply.kind_ != Kind::Response) return Result("admin.denied", {});
                Complete(Reply.Fields());
            });
            Watch->setFuture(T.result_);
        };
        Submit(1, Selected.job_.EncodeJob(), {}, [=](QCborMap Response) {
            auto V = admin::Challenge::Parse(Response.value(1).toByteArray());
            admin::SigningKey Key;
            if (Response.value(2).toArray() != QCborArray::fromStringList(Selected.roots_)
                || !V || !Key.Open(QString::fromLatin1(Selected.pc_.user_.toHex()), false)
                || !admin::Matches(*V, Selected.job_, Selected.pc_.user_, QUuid(Selected.pc_.id_).toRfc4122(),
                    Selected.generation_, Key.Public())) return Result("admin.changed", {});
            auto Approval = Key.Sign(*V, V->job_, V->context_);
            if (!Approval.Verify(Key.Public())) return Result("admin.signature", {});
            Submit(2, Approval.body_, Approval.signature_, [=](QCborMap Reply) {
                Result("admin.accepted", Reply.value(1).toByteArray());
            });
        });
    });
    QObject::connect(D, &QDialog::finished, D, [=](int R) {
        if (R != QDialog::Accepted) Result(R == 2 ? "admin.skip" : "cancel", {});
    });
    D->setAttribute(Qt::WA_DeleteOnClose);
    D->open();
}

void Approve(QWidget* Owner, std::shared_ptr<Client> Connection, Plan Pending, AdminResult Result)
{
    if (!Owner || !Connection || !Result || Pending.job_.EncodeJob().isEmpty() || Pending.generation_ <= 0) {
        if (Result) Result("admin.invalid", {});
        return;
    }
    auto Send = [=](int Command, std::function<void(Frame)> Done) {
        auto T = Connection->Submit({"admin.approve", Pending.pc_.id_, Pending.generation_, 15000, {{1, Command}}});
        auto* Watch = new QFutureWatcher<Frame>(Owner);
        QObject::connect(Watch, &QFutureWatcher<Frame>::finished, Owner, [=] {
            Watch->deleteLater();
            Done(Watch->result());
        });
        Watch->setFuture(T.result_);
    };
    Send(0, [=](Frame Reply) {
        if (Reply.kind_ != Kind::Response) return Result("admin.denied", {});
        if (Reply.Fields().value(1).toBool()) {
            if (Reply.Fields().value(2).toArray() != QCborArray::fromStringList(Pending.roots_))
                return Result("admin.changed", {});
            return registered(Owner, Connection, Pending, Result);
        }
        auto* D = Missing(Owner, Pending, [=](Choice Action) {
            if (Action != Choice::Request) return Result(Action == Choice::Skip ? "admin.skip" : "cancel", {});
            Send(7, [=](Frame F) { Result(F.kind_ == Kind::Response ? "admin.requested" : "admin.denied", {}); });
        });
        D->setAttribute(Qt::WA_DeleteOnClose);
        D->open();
    });
}
}
