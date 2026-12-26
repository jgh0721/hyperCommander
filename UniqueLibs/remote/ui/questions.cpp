#include "stdafx.h"
#include "questions.hpp"

/// 고유 라이브러리
#include "UniqueLibs/qtMessageDialog.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/interaction/answer.hpp"
/// 외부 라이브러리
#include <fmwidgets/SecretEdit.h>
#include <fmwidgets/LabelTone.h>
#include <fmstyle/Glyphs.h>

namespace hc::remote::ui
{
    using fm::style::Token;
    using hc::ui::MessageDialog;
    namespace
    {
        QLabel *label(QString Text, bool Small = false, Token Color = Token::Fg)
        {
            auto *L = new QLabel;
            L->setTextFormat(Qt::PlainText);
            L->setText(Text);
            L->setWordWrap(true);
            if (Small)
                L->setFont(fm::style::pixelFont(QApplication::font(), 12));
            auto Palette = L->palette();
            Palette.setColor(QPalette::WindowText, fm::style::themeColorsFor(L)[Color]);
            L->setPalette(Palette);
            return L;
        }
        QString knownHosts()
        {
            return QObject::tr("사용자의 %1 파일에 있는 지문은 여기서 지울 수 없습니다.")
                .arg(QDir::toNativeSeparators(QDir::home().filePath(".ssh/known_hosts")));
        }
        QJsonObject profile(const QJsonObject &Section, const QString &Id)
        {
            for (auto I : Section["items"].toArray())
                if (I.toObject()["id"] == Id)
                    return I.toObject();
            return {};
        }
    } // namespace

    QString KeyType(QString Algorithm)
    {
        if (Algorithm.startsWith("ecdsa-sha2-nistp"))
            return "ECDSA P-" + Algorithm.mid(QString("ecdsa-sha2-nistp").size());
        if (Algorithm == "ssh-rsa" || Algorithm.startsWith("rsa-sha2-"))
            return "RSA";
        if (Algorithm == "ssh-ed25519")
            return "ED25519";
        return Algorithm;
    }

    QDialog *Question(QWidget *Owner, const Frame &Prompt, const QJsonObject &Item, ResultHandler Answered,
                      ForgetHandler Forget)
    {
        auto M = Prompt.Fields();
        const bool Changed = Prompt.kind_ == Kind::Event && M.value(1).toString() == "host.changed";
        const auto Type = M.value(2).toString();
        const bool First = Type == "host.unknown", Otp = Type == "auth.otp", Key = Type == "auth.passphrase";
        if (!Changed && (Prompt.kind_ != Kind::Prompt ||
                         (!First && !Otp && !Key && Type != "auth.required" && Type != "auth.rejected")))
            return nullptr;
        auto *D = new QDialog(Owner->window());
        D->setWindowModality(Qt::WindowModal);
        D->setObjectName(Changed ? "host.changed" : Type);
        D->setWindowTitle(Changed ? QObject::tr("서버의 지문이 바뀌어 연결하지 않았습니다")
                          : First ? QObject::tr("처음 연결하는 서버입니다")
                          : Otp   ? QObject::tr("추가 인증이 필요합니다")
                          : Key   ? QObject::tr("키 비밀번호를 입력하세요")
                                  : QObject::tr("비밀번호를 입력하세요"));
        auto Host = Changed ? Item["host"].toString() : M.value(4).toString();
        auto Port = Changed ? Item["port"].toInt(22) : int(M.value(9).toInteger(22));
        if (Host.contains(':'))
            Host = "[" + Host + "]";
        if (!First && !Changed && !Item["user"].toString().isEmpty())
            Host.prepend(Item["user"].toString() + "@");
        if (!Otp || Port != 22)
            Host += ":" + QString::number(Port);
        auto Name = Item["name"].toString();
        auto *Rows = new QVBoxLayout(D);
        Rows->setSpacing(16);
        QLineEdit *Edit = nullptr;
        QComboBox *Retain = nullptr;
        if (Changed || First)
        {
            Rows->addWidget(label(First
                                      ? QObject::tr("서버 관리자가 알려 준 지문과 같은지 확인하세요. ‘저장하고 연결’을 "
                                                    "누르면 다음부터 묻지 않습니다.")
                                      : QObject::tr("서버를 다시 설치했거나 키를 바꿨다면 정상입니다. 그런 일이 없었다면 "
                                                    "다른 컴퓨터가 서버인 척하는 것일 수 있으니 관리자에게 확인하세요.")));
            auto *Card = new fm::ui::Card;
            Rows->addWidget(Card);
            auto *Grid = new QGridLayout(Card);
            Grid->setContentsMargins(16, 16, 16, 16);
            Grid->setVerticalSpacing(4);
            Grid->setHorizontalSpacing(16);
            Grid->setColumnMinimumWidth(0, 96);
            Grid->setColumnStretch(1, 1);
            auto Field = [&](int Row, QString Title, int Index, bool Pin = false) {
                auto *Caption = label(Title, false, Token::Fg2);
                Caption->setWordWrap(false);
                Grid->addWidget(Caption, Row, 0);
                auto *L = label(Index == 7 ? KeyType(M.value(Index).toString()) : M.value(Index).toString(), false,
                                Changed && Row ? Token::Danger : Token::Fg);
                if (Pin)
                {
                    L->setFont(fm::style::monoFontDelta(2));
                }
                L->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
                Grid->addWidget(L, Row, 1);
            };
            if (Changed)
            {
                Field(0, QObject::tr("저장된 지문"), 2, true);
                Field(1, QObject::tr("받은 지문"), 3, true);
            }
            else
            {
                Field(0, QObject::tr("지문"), 6, true);
                Field(1, QObject::tr("키 종류"), 7);
                Field(2, QObject::tr("접속한 주소"), 8);
            }
            if (Changed)
                Rows->addStretch();
        }
        else
        {
            if (Otp)
            {
                QStringList Instructions;
                for (int Index : {16, 15, 6})
                {
                    auto S = M.value(Index).toString().trimmed();
                    if (!S.isEmpty() && !Instructions.contains(S))
                        Instructions << S;
                }
                auto *Info = label(QObject::tr("서버가 보낸 안내: %1").arg(Instructions.join(" · ")), true, Token::Fg2);
                Info->setContentsMargins(16, 8, 16, 8);
                auto Palette = Info->palette();
                Palette.setColor(QPalette::Window, fm::style::themeColorsFor(D)[Token::Alt]);
                Info->setPalette(Palette);
                Info->setAutoFillBackground(true);
                auto *Scroll = new QScrollArea;
                Scroll->setFrameShape(QFrame::NoFrame);
                Scroll->setWidgetResizable(true);
                Scroll->setWidget(Info);
                Info->setAutoFillBackground(true);
                Scroll->setFixedHeight(qBound(32, Info->heightForWidth(576), 144));
                Rows->addWidget(Scroll);
            }
            auto *Grid = new QGridLayout;
            Grid->setSpacing(16);
            Grid->setColumnMinimumWidth(0, 128);
            Grid->setColumnStretch(1, 1);
            Rows->addLayout(Grid);
            auto Field = [&](int Row, QString Text, QWidget *Control) {
                auto *L = fm::ui::labelTone(new QLabel(Text), Token::Fg2);
                L->setBuddy(Control);
                Control->setAccessibleName(Text.remove('&'));
                Grid->addWidget(L, Row, 0);
                Grid->addWidget(Control, Row, 1, Otp ? Qt::Alignment(Qt::AlignLeft) : Qt::Alignment{});
            };
            Edit = Otp ? new QLineEdit(D) : new fm::ui::SecretEdit(D);
            Edit->setObjectName("remote.input");
            Edit->setMaxLength(MaxSecret);
            Edit->setDragEnabled(false);
            Edit->setEchoMode(Otp && M.value(11).toInteger() ? QLineEdit::Normal : QLineEdit::Password);
            Edit->setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
            Field(0,
                  Otp   ? QObject::tr("인증 코드(&V)")
                  : Key ? QObject::tr("키 비밀번호(&P)")
                        : QObject::tr("비밀번호(&P)"),
                  Edit);
            if (Otp)
            {
                Edit->setFixedWidth(200);
                Grid->addWidget(label(QObject::tr("코드는 저장하지 않습니다. 이 연결이 유지되는 동안 HyperEditor와 "
                                                  "HyperCompare에서 다시 묻지 않습니다."),
                                      true, Token::Fg3),
                                1, 1);
            }
            else
            {
                Retain = new QComboBox;
                Retain->addItems(
                    {QObject::tr("매번 묻기"), QObject::tr("연결을 닫을 때까지"), QObject::tr("Windows 계정으로 저장")});
                Retain->setCurrentIndex(qBound(0, int(M.value(10).toInteger()), 2));
                Field(1, QObject::tr("기억하기(&R)"), Retain);
                Grid->addWidget(
                    label(QObject::tr("‘Windows 계정으로 저장’을 고르면 이 PC의 현재 계정에서만 풀 수 있게 저장합니다."),
                          true, Token::Fg3),
                    2, 1);
                if (Type == "auth.rejected" || M.value(5).toInteger() > 1)
                {
                    auto *WarningRow = new QHBoxLayout;
                    WarningRow->setSpacing(8);
                    auto *Icon = new QLabel;
                    const auto Red = fm::style::themeColorsFor(D)[Token::Danger];
                    Icon->setPixmap(fm::style::glyphIcon(fm::style::Glyph::Warning, Red, 16).pixmap(16));
                    WarningRow->addWidget(Icon);
                    WarningRow->addWidget(
                        label(QObject::tr("서버가 비밀번호를 거절했습니다. 남은 시도 %1번").arg(M.value(14).toInteger()),
                              true, Token::Danger),
                        1);
                    Grid->addLayout(WarningRow, 3, 1);
                }
            }
            Rows->addStretch();
        }
        namespace Glyph = fm::ui::glyph;
        const auto Mark = Changed ? Glyph::Warning : First ? Glyph::Server : Otp ? Glyph::Key : Glyph::Lock;
        auto *Footer = hc::ui::ApplyDialogFrame(
            D, hc::ui::DialogFrameOptions{{}, Name.isEmpty() ? Host : Name + " · " + Host, Mark, true, true, false, true});
        auto Button = [&](QString Text, bool Left = false, bool Main = false) {
            auto *B = new hc::ui::ConnectionButton(Text);
            B->setAccessibleName(Text.remove('&'));
            B->setAutoDefault(false);
            if (Left)
                Footer->insertWidget(0, B);
            else
                hc::ui::MoveToFooter(Footer, B, Main);
            return B;
        };
        if (Changed)
        {
            auto *Header = D->findChild<fm::ui::DialogHeader *>();
            Header->setProperty("fmUseAccentBadge", true);
            Header->setTone(fm::ui::DialogHeader::Danger);
            QObject::connect(Button(QObject::tr("세부 정보"), true), &QPushButton::clicked, D, [=] {
                MessageDialog::information(
                    D, D->windowTitle(),
                    KeyType(M.value(5).toString()) + " · " + M.value(6).toString() + "\n" +
                        (M.value(7).toInteger() == 2 ? knownHosts() : QObject::tr("HyperCommander에 저장된 지문입니다.")));
            });
            auto *Remove = Button(QObject::tr("저장된 지문 지우기…"));
            Remove->setEnabled(bool(Forget) && M.value(7).toInteger() == 1);
            if (!Remove->isEnabled())
                Remove->setToolTip(M.value(7).toInteger() == 2 ? knownHosts()
                                                               : QObject::tr("연결 관리에서 저장된 지문을 확인하세요."));
            QObject::connect(Remove, &QPushButton::clicked, D, [=] { Forget(D, M.value(4).toString()); });
            auto *Close = Button(QObject::tr("닫기(&C)"), false, true);
            Close->setDefault(true);
            Close->setFocus(Qt::OtherFocusReason);
            QObject::connect(Close, &QPushButton::clicked, D, &QDialog::reject);
        }
        else
        {
            if (First)
                QObject::connect(Button(QObject::tr("지문 복사"), true), &QPushButton::clicked, D,
                                 [=] { QApplication::clipboard()->setText(M.value(6).toString()); });
            auto *Cancel = Button(QObject::tr("취소(&C)"));
            QObject::connect(Cancel, &QPushButton::clicked, D, &QDialog::reject);
            if (First)
                QObject::connect(Button(QObject::tr("이번만 연결(&T)")), &QPushButton::clicked, D, [D] { D->done(2); });
            auto *Ok = Button(First ? QObject::tr("저장하고 연결(&O)")
                              : Otp ? QObject::tr("확인(&O)")
                                    : QObject::tr("연결(&O)"),
                              false, true);
            QObject::connect(Ok, &QPushButton::clicked, D, &QDialog::accept);
            (First ? Cancel : Ok)->setDefault(true);
            if (Edit) {
                Edit->setFocus();
                QTimer::singleShot(0, Edit, [Edit] { if (Edit->isVisible()) Edit->setFocus(Qt::OtherFocusReason); });
            } else
                Cancel->setFocus();
            QObject::connect(D, &QDialog::finished, D, [=, Request = Prompt.request_](int Result) {
                QByteArray Input;
                if (Edit)
                {
                    if (Result == QDialog::Accepted)
                        Input = Edit->text().toUtf8();
                    Edit->setText({});
                }
                const auto Decision = !Result || Input.size() > MaxSecret || Input.contains('\0') ? Choice::Reject
                                      : First && Result == 1                                      ? Choice::Save
                                                                                                  : Choice::Once;
                auto Reply = Respond(Request, {M.value(1).toInteger(), Decision,
                                               Retain ? Remember(Retain->currentIndex()) : Remember::Ask,
                                               Decision == Choice::Reject ? QByteArrayView{} : QByteArrayView(Input)});
                Frame::Wipe(Input);
                if (Answered)
                    Answered(Reply);
            });
        }
        const int Width = qMax(640, D->minimumSizeHint().width());
        D->resize(Width, qMax(First || Changed ? 334 : 320, D->heightForWidth(Width)));
        return D;
    }

    void Watch(QWidget *Owner, std::shared_ptr<Client> Connection, Ticket Call, QJsonObject Profiles, ResultHandler Done,
               ResultHandler Event, ForgetHandler Forget)
    {
        auto *Watcher = new QFutureWatcher<Frame>(Owner);
        auto Dialog = std::make_shared<QPointer<QDialog>>();
        auto LastPrompt = std::make_shared<qint64>(0);
        auto Drain = [=] {
            while (auto F = Call.Take())
            {
                const auto M = F->Fields();
                if ((F->kind_ == Kind::Event || F->kind_ == Kind::Prompt) && Event)
                    Event(*F);
                const bool Changed = F->kind_ == Kind::Event && M.value(1).toString() == "host.changed";
                if (!Changed && F->kind_ != Kind::Prompt)
                    continue;
                if (!Changed && Call.result_.isFinished())
                    continue;
                if (!Changed)
                {
                    const auto Number = M.value(1).toInteger();
                    if (Number <= *LastPrompt)
                        continue;
                    *LastPrompt = Number;
                }
                auto Item = profile(Profiles, M.value(Changed ? 4 : 3).toString());
                auto *D =
                    Question(Owner, *F, Item, [Connection](const Frame &Answer) { Connection->Send(Answer); }, Forget);
                if (!D)
                {
                    Connection->Cancel(Call.id_);
                    continue;
                }
                if (D->parentWidget() != Owner)
                    QObject::connect(Owner, &QObject::destroyed, D, &QDialog::reject);
                if (!Changed)
                    *Dialog = D;
                D->setAttribute(Qt::WA_DeleteOnClose);
                D->open();
            }
        };
        QObject::connect(Watcher, &QObject::destroyed, [Connection, Call] {
            if (!Call.result_.isFinished())
                Connection->Cancel(Call.id_);
        });
        Call.OnEvent(Watcher, Drain);
        QObject::connect(Watcher, &QFutureWatcher<Frame>::finished, Owner, [=] {
            Drain();
            if (*Dialog && (*Dialog)->isVisible())
                (*Dialog)->reject();
            Watcher->deleteLater();
            if (Done)
                Done(Call.result_.result());
        });
        Watcher->setFuture(Call.result_);
    }

    void ForgetTrust(QWidget *Owner, std::shared_ptr<Client> Connection, QString Id, std::function<void()> Refresh)
    {
        if (MessageDialog::question(Owner, QObject::tr("저장된 지문 지우기"),
                                    QObject::tr("저장된 서버 지문을 지울까요? 다음 연결에서 지문을 다시 확인해야 합니다."),
                                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        Watch(Owner, Connection, Connection->Submit({"trust.forget", Id}), {}, [=](const Frame &F) {
            if (F.kind_ == Kind::Error)
                MessageDialog::warning(Owner, QObject::tr("서버 지문"), QObject::tr("지문을 지우지 못했습니다."));
            else if (F.Fields().value(2).toInteger())
                MessageDialog::information(Owner, QObject::tr("서버 지문"), knownHosts());
            if (Refresh)
                Refresh();
        });
    }
} // namespace hc::remote::ui
