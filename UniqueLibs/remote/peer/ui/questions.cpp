#include "stdafx.h"
#include "questions.hpp"

/// 모듈
#include "shared.hpp"
#include <windows.h>
#include "../host/model.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/client/client.hpp"
#include "commonLibs/remote/pair/pair.hpp"

namespace hc::remote::peer::ui
{
namespace
{
QString endpoint(QString Address, quint16 Port)
{
    if (Address.contains(':')) Address = "[" + Address + "]";
    return Address.isEmpty() ? QObject::tr("주소 직접 입력") : Address + ":" + QString::number(Port);
}

// 어느 단계에서 멈췄는지와 다음에 할 일. 모르는 코드는 그대로 보여 준다.
QString reason(const QString& Code, const QString& Host)
{
    if (Code == "peer.name")
        return QObject::tr("‘%1’ 주소를 찾을 수 없습니다. 이름을 확인하거나 IP 주소를 입력하세요.").arg(Host);
    if (Code == "peer.offline" || Code == "link.timeout")
        return QObject::tr("‘%1’에서 응답이 없습니다. 그 PC의 HyperCommander가 켜져 있고 다른 PC의 접속을 허용했는지 확인하세요.").arg(Host);
    if (Code == "peer.refused")
        return QObject::tr("그 PC가 같은 네트워크의 접속만 받고 있습니다. 그 PC의 설정 › 접속 허용에서 ‘인터넷에서 접속 허용’을 켜세요.");
    if (Code == "peer.dropped")
        return QObject::tr("그 PC가 연결을 바로 끊었습니다. 1분 뒤에 다시 하세요.");
    if (Code == "peer.version")
        return QObject::tr("‘%1’에서 다른 프로그램이나 맞지 않는 버전이 응답했습니다. 포트와 두 PC의 HyperCommander 버전을 확인하세요.").arg(Host);
    if (Code == "peer.self")
        return QObject::tr("이 PC의 주소입니다. 연결할 다른 PC의 주소를 입력하세요.");
    if (Code == "peer.expired")
        return QObject::tr("시간이 지났거나 이미 사용한 연결 코드입니다. 그 PC에서 새 코드를 만드세요.");
    if (Code == "peer.code")
        return QObject::tr("그 PC에 지금 표시된 연결 코드와 다릅니다. 코드를 다시 확인하거나 새로 만드세요.");
    if (Code == "peer.revoked")
        return QObject::tr("그 PC가 등록을 마치지 못했습니다. 새 코드를 만들어 다시 하세요.");
    if (Code == "peer.identity" || Code == "peer.storage")
        return QObject::tr("이 PC의 등록 정보를 읽거나 저장할 수 없습니다. HyperCommander 폴더의 쓰기 권한과 pc.identity 파일을 확인하세요.");
    if (Code == "peer.engine" || Code == "link.failed")
        return QObject::tr("연결에 쓰는 프로그램을 시작할 수 없습니다. HyperCommander를 다시 설치하세요.");
    return QObject::tr("주소와 연결 코드를 확인하세요. (%1)").arg(Code);
}

QGridLayout* form(QDialog* D)
{
    auto* Grid = new QGridLayout;
    Grid->setHorizontalSpacing(16);
    Grid->setVerticalSpacing(16);
    Grid->setColumnStretch(1, 1);
    static_cast<QVBoxLayout*>(D->layout())->addLayout(Grid);
    return Grid;
}
}

QDialog* IssueCode(QWidget* Owner, Model* Host)
{
    auto* D = dialog(Owner, QObject::tr("연결 코드"));
    auto* Card = new fm::ui::Card;
    auto* Top = new QVBoxLayout(Card);
    Top->setContentsMargins(16, 16, 16, 16);
    Top->setSpacing(8);
    auto* Code = label();
    auto Font = fm::style::monoFont(24, QFont::Bold);
    Code->setFont(Font);
    Code->setMinimumHeight(32);
    auto* Time = label({}, 15, Token::Fg2);
    Top->addWidget(Code, 0, Qt::AlignCenter);
    Top->addWidget(Time, 0, Qt::AlignCenter);
    D->layout()->addWidget(Card);
    auto* Grid = form(D);
    auto* Address = label();
    Address->setMinimumHeight(32);
    field(Grid, 0, QObject::tr("이 PC의 주소"), Address);
    auto* Scope = scope();
    field(Grid, 1, QObject::tr("할 수 있는 일"), Scope);
    auto* Help = label(QObject::tr("코드에 이 PC의 주소가 들어 있습니다. 코드를 아는 사람은 이 PC를 등록할 수 있으니 직접 쓰는 PC에만 입력하세요."), 12, Token::Fg3);
    Help->setWordWrap(true);
    Grid->addWidget(Help, 2, 1);
    auto* Footer = frame(D, QObject::tr("다른 PC에서 위치 메뉴(Alt+F1) › PC 추가를 열어 입력하세요"), glyph::Key, 416);
    auto* Copy = action(Footer, QObject::tr("코드 복사"), false, true);
    auto* New = action(Footer, QObject::tr("새 코드(&N)"));
    auto* Close = action(Footer, QObject::tr("닫기(&C)"), true);
    Close->setFocus(Qt::OtherFocusReason);
    auto* Timer = new QTimer(D);
    Timer->setInterval(250);
    auto Clear = [=] {
        Timer->stop();
        if (Copy->isEnabled() && !Code->text().isEmpty() && QApplication::clipboard()->ownsClipboard()
            && QApplication::clipboard()->text() == Code->text()) QApplication::clipboard()->clear();
        Code->clear();
        Copy->setEnabled(false);
    };
    auto Make = [=] {
        Clear();
        Time->setText(QObject::tr("연결 코드 만드는 중…"));
        Host->issue_(Scope->currentIndex() == 1);
    };
    auto Tick = [=] {
        auto Left = (Timer->property("until").toLongLong() - qint64(GetTickCount64()) + 999) / 1000;
        if (Left <= 0) {
            Clear();
            Host->cancel_();
            Time->setText(QObject::tr("시간이 지났습니다. 새 코드를 만드세요."));
        } else Time->setText(QObject::tr("남은 시간 %1분 %2초 · 한 번만 사용할 수 있습니다").arg(Left / 60).arg(Left % 60));
    };
    QObject::connect(Host, &Model::Code, D, [=](QString Text, QString Ip, qint64 Until) {
        if (Text.isEmpty()) return D->accept();
        auto& S = Host->state_.settings_;
        Address->setText(endpoint(Ip, S.port_) + (S.internet_ ? QObject::tr(" · 인터넷에서 접속") : QObject::tr(" · 같은 네트워크에서 접속")));
        Code->setText(Text);
        Copy->setEnabled(true);
        Timer->setProperty("until", Until);
        Timer->start();
        Tick();
    });
    QObject::connect(Timer, &QTimer::timeout, D, Tick);
    QObject::connect(Copy, &QPushButton::clicked, D, [=] {
        auto* Data = new QMimeData;
        for (auto Format : {"CanIncludeInClipboardHistory", "CanUploadToCloudClipboard", "ExcludeClipboardContentFromMonitorProcessing"})
            Data->setData(QString("application/x-qt-windows-mime;value=\"%1\"").arg(Format), QByteArray(4, 0));
        Data->setText(Code->text());
        QApplication::clipboard()->setMimeData(Data);
    });
    QObject::connect(Scope, &QComboBox::currentIndexChanged, D, Make);
    QObject::connect(New, &QPushButton::clicked, D, Make);
    QObject::connect(Close, &QPushButton::clicked, D, &QDialog::reject);
    QObject::connect(D, &QDialog::finished, Host, [=] { Clear(); Host->cancel_(); });
    Make();
    return fit(D);
}

QDialog* AddComputer(QWidget* Owner, std::shared_ptr<Client> Connection, std::function<void(QString)> Registered)
{
    auto* D = dialog(Owner, QObject::tr("PC 추가"));
    auto* Grid = form(D);
    auto* Code = new QLineEdit;
    auto Font = fm::style::monoFont(14, QFont::Bold);
    Code->setFont(Font);
    Code->setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
    Code->setMaxLength(48);
    Code->setContextMenuPolicy(Qt::NoContextMenu);
    for (auto Key : {QKeySequence::Copy, QKeySequence::Cut}) {
        auto* Block = new QShortcut(QKeySequence(Key), Code);
        Block->setContext(Qt::WidgetShortcut);
    }
    field(Grid, 0, QObject::tr("연결 코드(&K)"), Code);
    auto* Row = new QWidget;
    Row->setMinimumHeight(32);
    auto* Line = new QHBoxLayout(Row);
    Line->setSpacing(0);
    Line->setContentsMargins(0, 0, 0, 0);
    auto* Address = label();
    auto* Manual = new QLineEdit;
    Manual->setPlaceholderText(QObject::tr("IP 주소 또는 도메인 이름"));
    Manual->hide();
    auto* Edit = new QPushButton;
    fm::style::setButtonRole(Edit, fm::style::ButtonRole::Link);
    Edit->setFont(fm::style::pixelFont(Edit->font(), 12));
    auto SetLink = [Edit](const QString& Text) {
        Edit->setText(Text);
        Edit->setFixedWidth(Edit->fontMetrics().tightBoundingRect(Text).width() + 2 * 8);
    };
    SetLink(QObject::tr("직접 입력"));
    Line->addWidget(Address);
    Line->addWidget(Manual);
    Line->addWidget(Edit);
    Line->addStretch();
    field(Grid, 1, QObject::tr("주소"), Row);
    auto* Name = new QLineEdit;
    Name->setMaxLength(128);
    field(Grid, 2, QObject::tr("표시할 이름(&M)"), Name);
    auto* Auto = new QCheckBox(QObject::tr("HC를 시작할 때 자동으로 연결"));
    auto* Show = new QCheckBox(QObject::tr("드라이브 목록에 표시"));
    Auto->setChecked(true);
    Show->setChecked(true);
    auto* Checks = new QVBoxLayout;
    Checks->setSpacing(0);
    Auto->setMinimumHeight(32);
    Show->setMinimumHeight(32);
    Checks->addWidget(Auto);
    Checks->addWidget(Show);
    Grid->addLayout(Checks, 3, 1);
    auto* Hint = label(QObject::tr("같은 네트워크에 있으면 이 주소를 쓰지 않고 바로 연결합니다."), 12, Token::Fg3);
    Hint->setObjectName("hc.peer.add.hint");
    Hint->setWordWrap(true);
    Grid->addWidget(Hint, 4, 1);
    auto Tell = [=](const QString& Text, Token Tone) {
        auto Palette = Hint->palette();
        Palette.setColor(QPalette::WindowText, fm::style::themeColorsFor(Hint)[Tone]);
        Hint->setPalette(Palette);
        Hint->setText(Text);
        // 두 줄이 넘는 이유가 잘리지 않게 창을 늘린다. 안쪽 배치부터 계산해야 새 높이가 창까지 전해진다.
        for (auto* W = Hint->parentWidget(); W; W = W == D ? nullptr : W->parentWidget())
            if (W->layout()) W->layout()->activate();
        D->resize(D->width(), qMax(D->height(), D->heightForWidth(D->width())));
    };
    auto* Footer = frame(D, QObject::tr("연결할 PC에서 설정 › 접속 허용 › 연결 코드 만들기를 누르세요"), glyph::PlusSmall, 416);
    auto* Cancel = action(Footer, QObject::tr("취소(&C)"));
    auto* Ok = action(Footer, QObject::tr("등록하고 연결(&O)"), true);
    auto* Watch = new QFutureWatcher<Frame>(D);
    auto Validate = [=] {
        auto Parsed = pair::Code::Parse(Code->text());
        Address->setText(Parsed && Parsed->address_ ? endpoint(QHostAddress(Parsed->address_).toString(), Parsed->port_) : QString());
        Ok->setEnabled(Parsed && (Manual->isHidden() ? Parsed->address_ != 0 : !Manual->text().trimmed().isEmpty()));
    };
    QObject::connect(Code, &QLineEdit::textChanged, D, Validate);
    QObject::connect(Manual, &QLineEdit::textChanged, D, Validate);
    QObject::connect(Edit, &QPushButton::clicked, D, [=] {
        bool Direct = Manual->isHidden();
        Manual->setVisible(Direct);
        Address->setVisible(!Direct);
        SetLink(Direct ? QObject::tr("코드의 주소") : QObject::tr("직접 입력"));
        if (Direct) Manual->setFocus();
        Validate();
    });
    QObject::connect(Ok, &QPushButton::clicked, D, [=] {
        auto T = Connection->Submit({"peer.pair", {}, 0, 30000, {{1, Code->text().toLatin1()},
            {2, Manual->isHidden() ? QString() : Manual->text()}, {3, Name->text()}, {4, Auto->isChecked()}, {5, Show->isChecked()}}});
        D->setProperty("ticket", T.id_);
        D->setProperty("host", Manual->isHidden() ? Address->text() : Manual->text().trimmed());
        Code->setText({});
        Ok->setEnabled(false);
        for (int I = 0; I < Grid->count(); ++I) if (auto* W = Grid->itemAt(I)->widget()) W->setEnabled(false);
        Tell(QObject::tr("등록하는 중…"), Token::Fg3);
        Watch->setFuture(T.result_);
    });
    QObject::connect(Watch, &QFutureWatcher<Frame>::finished, D, [=] {
        auto R = Watch->result();
        D->setProperty("ticket", {});
        if (R.kind_ == Kind::Response) {
            auto Id = R.Fields().value(1).toString();
            Connection->Submit({"peer.status", Id});
            D->accept();
            if (Registered) Registered(Id);
            return;
        }
        for (int I = 0; I < Grid->count(); ++I) if (auto* W = Grid->itemAt(I)->widget()) W->setEnabled(true);
        const auto Failure = Error::Parse(R.Fields());
        Tell(QObject::tr("등록하지 못했습니다. %1").arg(reason(Failure ? Failure->code_ : QString(), D->property("host").toString())),
            Token::Danger);
        Code->setFocus();
    });
    QObject::connect(Cancel, &QPushButton::clicked, D, &QDialog::reject);
    QObject::connect(D, &QDialog::finished, D, [=] {
        Code->setText({});
        if (auto Id = D->property("ticket").toULongLong()) Connection->Cancel(Id);
    });
    Validate();
    Code->setFocus();
    return fit(D);
}

QDialog* Original(QWidget* Owner, QString Computer, QString Path, std::optional<quint64> Bytes, bool LargeOnly,
    std::function<void(bool)> Remember)
{
    auto* D = dialog(Owner, QObject::tr("이 형식은 원본을 받아야 볼 수 있습니다"));
    auto* Grid = form(D);
    Grid->setColumnStretch(1, 0);
    Grid->setColumnStretch(0, 1);
    auto Text = Bytes ? QObject::tr("%1에서 %2 MB를 받아 임시 파일로 엽니다. 창을 닫으면 임시 파일을 지웁니다.")
        .arg(Computer).arg((*Bytes / 1'000'000) + (*Bytes % 1'000'000 != 0)) :
        QObject::tr("%1에서 크기를 알 수 없는 파일을 받아 임시 파일로 엽니다. 창을 닫으면 임시 파일을 지웁니다.").arg(Computer);
    auto* Body = label(Text);
    Body->setWordWrap(true);
    Grid->addWidget(Body, 0, 0);
    auto* Limit = new QCheckBox(QObject::tr("20 MB보다 큰 파일만 묻기"));
    Limit->setMinimumHeight(32);
    Limit->setChecked(LargeOnly);
    Grid->addWidget(Limit, 1, 0);
    static_cast<QVBoxLayout*>(D->layout())->addStretch();
    auto* Footer = frame(D, Computer + " " + Path, glyph::File, 264);
    QObject::connect(action(Footer, QObject::tr("취소(&C)")), &QPushButton::clicked, D, &QDialog::reject);
    auto* Open = action(Footer, QObject::tr("받아서 열기(&O)"), true);
    Open->setDefault(true);
    Open->setFocus(Qt::OtherFocusReason);
    QObject::connect(Open, &QPushButton::clicked, D, &QDialog::accept);
    QObject::connect(D, &QDialog::accepted, D, [=] { if (Remember) Remember(Limit->isChecked()); });
    return fit(D);
}
}
