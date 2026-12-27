#include "stdafx.h"
#include "accept.hpp"

/// 모듈
#include "questions.hpp"
#include "elevation.hpp"
#include "shared.hpp"
#include "../host/reach.hpp"
/// 외부 라이브러리
#include <fmwidgets/DetailDelegate.h>
#include <fmstyle/Glyphs.h>

namespace hc::remote::peer::ui
{
namespace
{
QPixmap dot(QWidget* Widget, bool On, int Size = 8)
{
    QPixmap Pixmap(QSize(Size, Size) * Widget->devicePixelRatioF());
    Pixmap.setDevicePixelRatio(Widget->devicePixelRatioF());
    Pixmap.fill(Qt::transparent);
    QPainter P(&Pixmap);
    P.setRenderHint(QPainter::Antialiasing);
    auto Color = fm::style::themeColorsFor(Widget)[On ? Token::Ok : Token::Fg3];
    P.setPen(Color);
    if (On) P.setBrush(Color);
    P.drawEllipse(QRectF(0.5, 0.5, 7, 7).translated((Size - 8) / 2, (Size - 8) / 2));
    P.end();
    return Pixmap;
}

QWidget* status(QLabel*& Light, QLabel*& Text, QPushButton* Button = nullptr)
{
    auto* Row = new QWidget;
    auto* Line = new QHBoxLayout(Row);
    Line->setContentsMargins(0, 0, 0, 0);
    Line->setSpacing(8);
    Line->addWidget(Light = label());
    Line->addWidget(Text = label({}, 12));
    if (Button) {
        Button->setFont(fm::style::pixelFont(Button->font(), 12));
        Button->setFixedSize(Button->fontMetrics().horizontalAdvance(Button->text()) + 16, 24);
        Line->addWidget(Button);
    }
    Line->addStretch();
    Row->setMinimumHeight(32);
    return Row;
}
}

QWidget* UpdateNotice(QWidget* Parent, const UpdateBand& State, std::function<void()> Retry)
{
    auto* Notice = new QWidget(Parent);
    auto Colors = fm::style::themeColorsFor(Notice);
    auto Fill = [](QWidget* Item, QColor Color) {
        auto Palette = Item->palette();
        Palette.setColor(QPalette::Window, Color);
        Item->setAutoFillBackground(true);
        Item->setPalette(Palette);
    };
    Fill(Notice, Colors[Token::Alt]);
    auto* Rows = new QVBoxLayout(Notice);
    Rows->setContentsMargins(0, 0, 0, 0);
    Rows->setSpacing(0);
    auto Rule = [&] {
        auto* Item = new QWidget;
        Item->setFixedHeight(1);
        Fill(Item, Colors[Token::Line]);
        Rows->addWidget(Item);
    };
    Rule();
    auto* Line = new QHBoxLayout;
    Line->setContentsMargins(16, 8, 16, 8);
    Line->setSpacing(16);
    Rows->addLayout(Line);
    auto* Light = label();
    QPixmap Pixels(QSize(8, 8) * Notice->devicePixelRatioF());
    Pixels.setDevicePixelRatio(Notice->devicePixelRatioF());
    Pixels.fill(Qt::transparent);
    QPainter Paint(&Pixels);
    Paint.setRenderHint(QPainter::Antialiasing);
    Paint.setPen(Qt::NoPen);
    Paint.setBrush(Colors[Token::Shield]);
    Paint.drawEllipse(QRectF(0, 0, 8, 8));
    Paint.end();
    Light->setPixmap(Pixels);
    Line->addWidget(Light);
    auto* Text = new QVBoxLayout;
    Text->setSpacing(0);
    auto* Title = label(State.title_);
    auto Bold = Title->font();
    Bold.setBold(true);
    Title->setFont(Bold);
    Title->setWordWrap(true);
    Text->addWidget(Title);
    auto* Detail = label(State.detail_, 12, Token::Fg2);
    Detail->setWordWrap(true);
    Text->addWidget(Detail);
    Line->addLayout(Text, 1);
    auto* Now = new QPushButton(QObject::tr("지금 다시 연결"));
    fm::style::setSmall(Now);
    Now->setFixedSize(98, 24);
    Now->setFont(fm::style::pixelFont(Now->font(), 12));
    Now->setEnabled(bool(Retry));
    QObject::connect(Now, &QPushButton::clicked, Notice, [Retry] { if (Retry) Retry(); });
    Line->addWidget(Now);
    Rule();
    Notice->setHidden(!State.visible_);
    return Notice;
}

struct Accept::Page
{
    Accept* owner_;
    Model* host_;
    Settings draft_;
    QHash<QByteArray, Access> edits_;
    bool dirty_ = false, loading_ = false;
    QByteArray id_;
    QPushButton *issue_, *remove_, *service_, *stop_, *disconnect_, *addressEdit_;
    QCheckBox *enabled_, *internet_, *login_, *permanent_, *password_, *admin_, *terminal_;
    QSpinBox* port_;
    QLabel *single_, *address_, *firewall_, *installed_, *ipDot_, *ruleDot_, *serviceDot_, *hint_, *info_, *percent_, *noTask_;
    fm::ui::Card *left_, *right_;
    fm::ui::DetailTree* tree_;
    QComboBox *manage_, *roots_;
    QProgressBar* progress_;
    QWidget *editor_, *jobs_, *noPeers_;
    QComboBox* task_;

    void controls(QVBoxLayout* Rows)
    {
        auto* Header = new QHBoxLayout;
        auto* Heading = new QVBoxLayout;
        Heading->setSpacing(4);
        Header->addLayout(Heading, 1);
        Header->setSpacing(8);
        Heading->addWidget(label(tr("접속 허용"), 20));
        Heading->addWidget(info_ = label(tr("등록한 PC의 HyperCommander가 이 PC의 파일을 관리할 수 있게 합니다."), 12, Token::Fg2));
        Header->addWidget(issue_ = new QPushButton(tr("연결 코드 만들기(&N)…")), 0, Qt::AlignTop);
        fm::style::setButtonRole(issue_, fm::style::ButtonRole::Primary);
        Header->addWidget(remove_ = new QPushButton(tr("등록 해제(&D)")), 0, Qt::AlignTop);
        Rows->addLayout(Header);
        auto* Box = new fm::ui::Card;
        auto* Layout = new QHBoxLayout(Box);
        Layout->setContentsMargins(16, 16, 16, 16);
        auto* Flags = new QVBoxLayout;
        Layout->addLayout(Flags, 1);
        Flags->setSpacing(0);
        Flags->addWidget(enabled_ = new QCheckBox(tr("다른 PC의 접속 허용(&W)")));
        Flags->addWidget(internet_ = new QCheckBox(tr("인터넷에서 접속 허용(&I)")));
        Flags->addWidget(hint_ = label({}, 12, Token::Fg3));
        hint_->setContentsMargins(24, 0, 0, 0);
        hint_->setWordWrap(true);
        Flags->addWidget(login_ = new QCheckBox(tr("Windows에 로그인할 때 창 없이 시작")));
        for (auto* Box : {enabled_, internet_, login_}) Box->setMinimumHeight(32);
        Flags->addStretch();
        auto* Grid = new QGridLayout;
        Grid->setSpacing(8);
        Grid->setColumnMinimumWidth(1, 256);
        port_ = new QSpinBox;
        port_->setRange(1, 65535);
        port_->setFixedSize(96, 32);
        port_->setButtonSymbols(QAbstractSpinBox::NoButtons);
        field(Grid, 0, tr("포트"), port_);
        addressEdit_ = new QPushButton(tr("바꾸기…"));
        field(Grid, 1, tr("외부 주소"), status(ipDot_, address_, addressEdit_));
        field(Grid, 2, tr("방화벽"), status(ruleDot_, firewall_));
        service_ = new QPushButton;
        field(Grid, 3, tr("관리자 작업"), status(serviceDot_, installed_, service_));
        Layout->addLayout(Grid);
        Rows->addWidget(Box);
        auto* Body = new QHBoxLayout;
        Body->setSpacing(16);
        Rows->addLayout(Body, 1);
        Body->addWidget(left_ = new fm::ui::Card(tr("등록한 PC")), 1);
        Body->addWidget(right_ = new fm::ui::Card(tr("PC 선택")));
        right_->setFixedWidth(416);
        auto* List = new QVBoxLayout(left_);
        List->setContentsMargins(0, 0, 0, 0);
        List->addWidget(tree_ = new fm::ui::DetailTree);
        tree_->setFrameShape(QFrame::NoFrame);
        tree_->setIndentation(12);
        tree_->setAllColumnsShowFocus(true);
        owner_->setFocusProxy(tree_);
        tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
        tree_->setHeaderLabels({tr("PC / 마지막 접속"), tr("범위"), tr("상태")});
        tree_->setIconSize({16, 16});
        tree_->header()->setStretchLastSection(false);
        tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree_->setColumnWidth(1, 104);
        tree_->setColumnWidth(2, 128);
        auto* Empty = new QVBoxLayout(tree_->viewport());
        Empty->addStretch();
        Empty->addWidget(noPeers_ = new QWidget);
        auto* Lines = new QVBoxLayout(noPeers_);
        Lines->setContentsMargins(0, 0, 0, 0);
        Lines->addWidget(label(tr("등록한 PC가 없습니다.")), 0, Qt::AlignCenter);
        auto* Hint = label(tr("연결 코드를 만든 뒤 다른 PC에서 위치 메뉴(Alt+F1) › PC 추가를 열어 입력하세요."), 15, Token::Fg3);
        Hint->setForegroundRole(QPalette::WindowText);
        Hint->setWordWrap(true);
        Hint->setAlignment(Qt::AlignCenter);
        Lines->addWidget(Hint);
        Empty->addStretch();
        auto* Right = new QVBoxLayout(right_);
        Right->setContentsMargins(0, 0, 0, 0);
        Right->addWidget(editor_ = new QWidget);
        auto* Edit = new QVBoxLayout(editor_);
        Edit->setContentsMargins(16, 12, 16, 16);
        Edit->setSpacing(12);
        auto* Form = new QGridLayout;
        Form->setSpacing(8);
        Form->setVerticalSpacing(0);
        field(Form, 0, tr("할 수 있는 일"), manage_ = scope());
        field(Form, 1, tr("드라이브"), roots_ = new QComboBox);
        Form->setRowMinimumHeight(0, 40);
        Form->setRowMinimumHeight(1, 40);
        roots_->addItems({tr("모두"), tr("드라이브와 폴더 선택…")});
        permanent_ = new QCheckBox(tr("영구 삭제 허용"));
        password_ = new QCheckBox(tr("비밀번호 관리에 저장한 압축\n비밀번호 사용"));
        admin_ = new QCheckBox(tr("관리자 작업 대행"));
        terminal_ = new QCheckBox(tr("터미널과 명령 실행"));
        int Row = 2;
        for (auto* Item : {permanent_, password_, admin_, terminal_}) {
            Item->setMinimumHeight(32);
            Form->addWidget(Item, Row++, 1);
        }
        Edit->addLayout(Form);
        auto* Rule = new QFrame;
        Rule->setFrameShape(QFrame::HLine);
        Edit->addWidget(Rule);
        Edit->addWidget(jobs_ = new QWidget);
        auto* Jobs = new QGridLayout(jobs_);
        Jobs->setContentsMargins(0, 0, 0, 0);
        Jobs->setSpacing(8);
        Jobs->setVerticalSpacing(6);
        auto* Title = label(tr("지금 맡긴 작업"));
        auto Font = Title->font();
        Font.setBold(true);
        Title->setFont(Font);
        Jobs->addWidget(Title, 0, 0);
        Jobs->setColumnStretch(0, 1);
        Jobs->addWidget(task_ = new QComboBox, 1, 0);
        Jobs->addWidget(single_ = label(), 1, 0);
        Jobs->addWidget(noTask_ = label(tr("맡긴 작업이 없습니다."), 15, Token::Fg2), 1, 0);
        Jobs->addWidget(percent_ = label({}, 12), 1, 1);
        progress_ = new QProgressBar;
        progress_->setFixedHeight(4);
        progress_->setTextVisible(false);
        Jobs->addWidget(progress_, 2, 0, 1, 2);
        auto* Buttons = new QHBoxLayout;
        Buttons->setSpacing(8);
        Buttons->addWidget(stop_ = new QPushButton(tr("작업 중지")));
        Buttons->addWidget(disconnect_ = new QPushButton(tr("연결 끊기")));
        Buttons->addStretch();
        Jobs->addLayout(Buttons, 3, 0, 1, 2);
        Edit->addStretch();
    }

    void settings()
    {
        if (loading_) return;
        draft_ = {enabled_->isChecked(), internet_->isChecked(), login_->isChecked(), quint16(port_->value()), draft_.address_};
        dirty_ = true;
        emit owner_->Changed();
        refresh();
    }

    void modify()
    {
        if (loading_ || !edits_.contains(id_)) return;
        auto& V = edits_[id_];
        V.manage_ = manage_->currentIndex() == 1;
        V.permanent_ = V.manage_ && permanent_->isChecked();
        V.password_ = password_->isChecked();
        V.admin_ = V.manage_ && admin_->isChecked();
        V.terminal_ = terminal_->isChecked();
        emit owner_->Changed();
        refresh();
    }

    void folders(int Choice)
    {
        if (!edits_.contains(id_)) return;
        if (!Choice) edits_[id_].roots_ = {"*"};
        else {
            auto Id = id_;
            std::unique_ptr<QDialog> Window(dialog(owner_, tr("드라이브와 폴더 선택")));
            auto& D = *Window;
            auto* Layout = static_cast<QVBoxLayout*>(D.layout());
            auto* List = new QListWidget;
            for (auto Path : edits_[Id].roots_) if (Path != "*") List->addItem(Path);
            Layout->addWidget(List);
            auto* Footer = frame(&D, tr("이 PC에서 허용할 폴더를 선택하세요."), glyph::Folder, 416);
            connect(action(Footer, tr("폴더 추가…"), false, true), &QPushButton::clicked, &D, [&] {
                auto Path = QFileDialog::getExistingDirectory(&D);
                if (!Path.isEmpty() && List->findItems(Path, Qt::MatchFixedString).isEmpty()) List->addItem(Path);
            });
            connect(action(Footer, tr("제거"), false, true), &QPushButton::clicked, &D, [&] { delete List->takeItem(List->currentRow()); });
            connect(action(Footer, tr("취소")), &QPushButton::clicked, &D, &QDialog::reject);
            auto* Ok = action(Footer, tr("확인(&O)"), true);
            auto Update = [=] { Ok->setEnabled(List->count() > 0); };
            connect(List->model(), &QAbstractItemModel::rowsInserted, &D, Update);
            connect(List->model(), &QAbstractItemModel::rowsRemoved, &D, Update);
            Update();
            connect(Ok, &QPushButton::clicked, &D, &QDialog::accept);
            if (D.exec() != QDialog::Accepted || Id != id_ || !List->count()) return refresh();
            QStringList Paths;
            for (int I = 0; I < List->count(); ++I) Paths << List->item(I)->text();
            edits_[Id].roots_ = Paths;
        }
        modify();
    }

    void refresh()
    {
        loading_ = true;
        const auto& S = host_->state_;
        if (!dirty_) draft_ = S.settings_;
        enabled_->setChecked(draft_.enabled_);
        internet_->setChecked(draft_.internet_);
        login_->setChecked(draft_.login_);
        port_->setValue(draft_.port_);
        for (QWidget* W : QList<QWidget*>{internet_, login_, port_}) W->setEnabled(draft_.enabled_);
        addressEdit_->setEnabled(draft_.enabled_ && draft_.internet_);
        hint_->setText(tr("공유기에서 %1 포트를 이 PC로 연결해 두어야 합니다.\n끄면 같은 네트워크에서만 접속할 수 있습니다.").arg(draft_.port_));
        auto Ip = draft_.address_.isEmpty() ? S.address_ : draft_.address_;
        ipDot_->setPixmap(dot(owner_, !Ip.isEmpty() && Guidance(Ip).isEmpty()));
        address_->setText(Ip.isEmpty() ? tr("확인 안 됨") : address_->fontMetrics().elidedText(Ip, Qt::ElideMiddle, 160));
        address_->setToolTip(Ip);
        ruleDot_->setPixmap(dot(owner_, S.firewall_));
        firewall_->setText(S.firewall_ ? tr("규칙 등록됨") : tr("규칙 없음"));
        serviceDot_->setPixmap(dot(owner_, S.service_));
        installed_->setText(S.service_ ? tr("서비스 등록됨") : tr("등록 안 됨"));
        service_->setText(S.service_ ? tr("제거…") : tr("등록…"));
        service_->setFixedWidth(service_->fontMetrics().horizontalAdvance(service_->text()) + 16);
        service_->setEnabled(S.service_ ? bool(host_->removeService_) : bool(host_->install_));
        issue_->setEnabled(S.listening_ && draft_ == S.settings_);
        auto Message = S.message_;
        if (!host_->Owner()) Message = tr("접속 설정은 먼저 실행한 HyperCommander에서 바꿀 수 있습니다.");
        else if (Message.isEmpty() && draft_.internet_ && draft_.enabled_) Message = Guidance(Ip);
        info_->setText(Message.isEmpty() ? tr("등록한 PC의 HyperCommander가 이 PC의 파일을 관리할 수 있게 합니다.") : Message);
        QSet<QByteArray> Seen;
        for (auto& Pc : S.peers_) {
            Seen.insert(Pc.id_);
            auto& Draft = edits_[Pc.id_];
            if (Draft.generation_ != Pc.generation_ || Draft.key_ != Pc.key_) Draft = Pc;
            else Draft.name_ = Pc.name_;
        }
        edits_.removeIf([&](auto It) { return !Seen.contains(It.key()); });
        if (!Seen.contains(id_)) id_ = S.peers_.isEmpty() ? QByteArray{} : S.peers_.front().id_;
        left_->setTitle(tr("등록한 PC %1대").arg(Seen.size()));
        while (tree_->topLevelItemCount() > S.peers_.size()) delete tree_->takeTopLevelItem(tree_->topLevelItemCount() - 1);
        int Index = 0;
        for (const auto& Pc : S.peers_) {
            auto* Row = tree_->topLevelItem(Index++);
            if (!Row) Row = new QTreeWidgetItem(tree_);
            Row->setText(0, Pc.name_);
            Row->setToolTip(0, Pc.name_.toHtmlEscaped());
            Row->setData(0, Qt::UserRole, Pc.id_);
            bool Online = S.connected_.contains(Pc.id_);
            auto When = Online ? S.connected_[Pc.id_] : S.last_.value(Pc.id_);
            auto Time = When.date() == QDate::currentDate() ? tr("오늘 ") + When.toString("HH:mm") : When.toString("yyyy-MM-dd HH:mm");
            if (!Online && !When.isValid()) Time = tr("접속한 적 없음");
            Row->setData(0, fm::ui::DetailDelegate::Detail, Online ? tr("%1부터 접속 중").arg(Time) : Time);
            Row->setIcon(0, fm::style::glyphIcon(fm::style::Glyph::Network, fm::style::themeColorsFor(tree_)[Token::Fg2], 16));
            Row->setText(1, edits_[Pc.id_].manage_ ? tr("파일 관리") : tr("보기만"));
            Row->setText(2, Online ? tr("접속 중") : tr("접속 안 함"));
            Row->setIcon(2, QIcon(dot(tree_, Online, 16)));
            for (int C : {1, 2}) Row->setFont(C, fm::style::pixelFont(owner_->font(), 12));
            if (id_ == Pc.id_ && tree_->currentItem() != Row) tree_->setCurrentItem(Row);
        }
        bool Has = !id_.isEmpty();
        noPeers_->setVisible(S.peers_.isEmpty());
        editor_->setVisible(Has);
        remove_->setEnabled(Has);
        auto V = edits_.value(id_);
        right_->setTitle(Has ? right_->fontMetrics().elidedText(V.name_, Qt::ElideRight, right_->width() - 32) : tr("PC 선택"));
        right_->setToolTip(V.name_.toHtmlEscaped());
        manage_->setCurrentIndex(V.manage_ ? 1 : 0);
        roots_->setCurrentIndex(V.roots_ == QStringList{"*"} ? 0 : 1);
        roots_->setToolTip(V.roots_.join("\n"));
        permanent_->setChecked(V.permanent_);
        permanent_->setEnabled(V.manage_);
        password_->setChecked(V.password_);
        admin_->setChecked(V.admin_);
        admin_->setEnabled(V.manage_ && bool(host_->install_));
        terminal_->setChecked(V.terminal_);
        disconnect_->setEnabled(S.connected_.contains(id_));
        const auto Tasks = S.tasks_.value(id_);
        auto Current = task_->currentData();
        if (!task_->view()->isVisible()) {
            task_->clear();
            for (auto& Job : Tasks) task_->addItem(Job.title_, Job.id_);
            task_->setCurrentIndex(qMax(0, task_->findData(Current)));
        }
        int Percent = 0;
        for (auto& Job : Tasks) if (Job.id_ == task_->currentData()) Percent = Job.percent_;
        single_->setVisible(Tasks.size() == 1);
        single_->setText(Tasks.isEmpty() ? QString() : single_->fontMetrics().elidedText(Tasks.first().title_, Qt::ElideMiddle, 318));
        task_->setVisible(Tasks.size() > 1);
        noTask_->setVisible(Tasks.isEmpty());
        percent_->setVisible(!Tasks.isEmpty());
        percent_->setText(QString::number(Percent) + "%");
        progress_->setVisible(!Tasks.isEmpty());
        progress_->setValue(Percent);
        stop_->setEnabled(!Tasks.isEmpty());
        loading_ = false;
    }

    void bind()
    {
        connect(host_, &Model::Changed, owner_, [this] { refresh(); });
        for (auto* Box : {enabled_, internet_, login_}) connect(Box, &QCheckBox::clicked, owner_, [this] { settings(); });
        connect(port_, &QSpinBox::valueChanged, owner_, [this] { settings(); });
        connect(addressEdit_, &QPushButton::clicked, owner_, [this] {
            bool Ok = false;
            auto Name = hc::ui::InputDialog::getText(owner_, tr("외부 주소"), tr("공인 IP 주소 또는 DDNS 이름을 입력하세요. 비우면 공유기에 묻습니다."),
                QLineEdit::Normal, draft_.address_, &Ok).trimmed();
            if (!Ok || Name.size() > 255) return;
            draft_.address_ = Name;
            settings();
        });
        connect(tree_, &QTreeWidget::currentItemChanged, owner_, [this](QTreeWidgetItem* Row) {
            if (loading_ || !Row) return;
            id_ = Row->data(0, Qt::UserRole).toByteArray();
            refresh();
        });
        connect(task_, &QComboBox::activated, owner_, [this] { refresh(); });
        connect(manage_, &QComboBox::activated, owner_, [this] { modify(); });
        connect(roots_, &QComboBox::activated, owner_, [this](int Index) { folders(Index); });
        auto Register = [this] {
            auto* D = Enroll(owner_, host_);
            D->setAttribute(Qt::WA_DeleteOnClose);
            D->open();
        };
        connect(service_, &QPushButton::clicked, owner_, [this, Register] {
            if (!host_->state_.service_) return Register();
            if (MessageDialog::question(owner_, tr("관리자 작업"), tr("모든 PC의 관리자 작업 대행을 해제하고 서비스를 제거할까요?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) host_->removeService_();
        });
        connect(admin_, &QCheckBox::clicked, owner_, [this, Register](bool Checked) {
            if (!Checked) return modify();
            refresh();
            Register();
        });
        for (auto* Box : {permanent_, password_}) connect(Box, &QCheckBox::clicked, owner_, [this] { modify(); });
        connect(terminal_, &QCheckBox::clicked, owner_, [this](bool Checked) {
            auto Id = id_;
            if (Checked && MessageDialog::question(owner_, tr("터미널과 명령 실행"),
                tr("드라이브와 폴더 설정과 관계없이 이 사용자가 열 수 있는 모든 파일에 접근하고 명령을 실행할 수 있습니다. 허용할까요?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return refresh();
            if (Id == id_) { terminal_->setChecked(Checked); modify(); }
        });
        connect(issue_, &QPushButton::clicked, owner_, [this] {
            auto* D = IssueCode(owner_, host_);
            D->setAttribute(Qt::WA_DeleteOnClose);
            D->open();
        });
        connect(remove_, &QPushButton::clicked, owner_, [this] {
            auto Pc = edits_.value(id_);
            if (MessageDialog::question(owner_, tr("등록 해제"), tr("%1의 등록을 해제하고 연결을 끊을까요?").arg(Pc.name_),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes
                && edits_.value(Pc.id_).key_ == Pc.key_) host_->revoke_(Pc.id_);
        });
        connect(stop_, &QPushButton::clicked, owner_, [this] { host_->stop_(task_->currentData().toString()); });
        connect(disconnect_, &QPushButton::clicked, owner_, [this] { host_->disconnect_(id_); });
    }
};

Accept::Accept(Model* Host, QWidget* Parent) : QWidget(Parent), page_(std::make_unique<Page>())
{
    setObjectName("hc.settings.peer");
    if (!Host) Host = new Model(this);
    if (Host->refresh_) Host->refresh_();
    page_->owner_ = this;
    page_->host_ = Host;
    auto* Rows = new QVBoxLayout(this);
    Rows->setContentsMargins(8, 0, 8, 0);
    Rows->setSpacing(16);
    page_->controls(Rows);
    page_->bind();
    page_->refresh();
    setEnabled(Host->Owner());
}

Accept::~Accept() = default;

void Accept::Commit()
{
    auto& P = *page_;
    if (!P.host_->Owner()) return;
    QList<Access> Updates;
    for (auto& Pc : P.host_->state_.peers_)
        if (P.edits_.contains(Pc.id_) && Pc != P.edits_.value(Pc.id_)) Updates << P.edits_.value(Pc.id_);
    if (P.dirty_ || !Updates.isEmpty()) P.host_->apply_(P.draft_, Updates);
    if (P.host_->plugins_) P.host_->plugins_();
    P.dirty_ = false;
}
}
