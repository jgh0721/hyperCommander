#include "stdafx.h"
#include "connections.hpp"

/// 고유 라이브러리
#include "import.hpp"
#include "commonLibs/remote/ipc/identity.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
/// 외부 라이브러리
#include <fmwidgets/SettingsWidgets.h>
#include <fmwidgets/LabelTone.h>
#include <fmwidgets/DetailDelegate.h>
#include <fmwidgets/StatusDot.h>
#include <fmstyle/Glyphs.h>

namespace hc::remote::ui
{
    using fm::style::Token;
    using fm::ui::DetailDelegate;
    using hc::ui::MessageDialog;
    namespace
    {
        using fm::ui::statusDot;
        void setStatus(QTreeWidgetItem *Row, QString State)
        {
            Row->setText(2, State);
            const bool Off = State == QObject::tr("연결 안 됨");
            const auto Tone = Off ? Token::Fg2 : State == QObject::tr("연결됨") ? Token::Ok : Token::Warn;
            Row->setIcon(2, QIcon(statusDot(Row->treeWidget(), Tone, Off, Row->treeWidget()->iconSize().width())));
        }
        QString method(const QJsonObject &I)
        {
            QString Result;
            for (auto V : I["auth"].toArray())
            {
                auto Kind = V.toObject()["kind"].toString();
                if (Kind == "key")
                    return QObject::tr("키 파일");
                if (Result.isEmpty())
                    Result = Kind == "agent"                                 ? QObject::tr("에이전트")
                             : I["remember"].toObject()["password"] == "ask" ? QObject::tr("매번 묻기")
                                                                             : QObject::tr("비밀번호");
            }
            return Result;
        }
        QLabel *note(QString Text)
        {
            auto *L = new QLabel;
            L->setTextFormat(Qt::PlainText);
            L->setText(Text);
            L->setWordWrap(true);
            L->setFont(fm::style::pixelFont(QApplication::font(), 12));
            return L;
        }
        QPushButton *button(QString Name, QString Text)
        {
            auto *B = new QPushButton(Text);
            B->setAutoDefault(false);
            B->setObjectName("remote." + Name);
            B->setAccessibleName(Text.remove('&'));
            return B;
        }
        QComboBox *combo(QStringList Titles, QStringList Values = {})
        {
            auto *C = new QComboBox;
            C->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            for (int N = 0; N < Titles.size(); ++N)
                C->addItem(Titles[N], Values.value(N, Titles[N]));
            return C;
        }
        QComboBox *numbers(QList<int> Values, QString Format)
        {
            auto *C = combo({});
            for (int N : Values)
                C->addItem(Format.arg(N), N);
            return C;
        }
        QJsonObject lookup(QJsonObject Section, QString Id)
        {
            for (auto V : Section["items"].toArray())
                if (V.toObject()["id"] == Id)
                    return V.toObject();
            return {};
        }
        QString address(const QJsonObject &Section, const QJsonObject &I)
        {
            auto Address = I["user"].toString() + "@" + I["host"].toString();
            if (I["port"] != 22)
                Address += QObject::tr(" · 포트 %1").arg(I["port"].toInt());
            if (!I["jumpId"].isNull())
                Address += QObject::tr(" · %1 경유").arg(lookup(Section, I["jumpId"].toString())["name"].toString());
            return Address;
        }
    } // namespace
    Connections::Connections(QString Config, QWidget *Parent) : QWidget(Parent), config_(std::move(Config))
    {
        setObjectName("hc.settings.connections");
        auto *Rows = new QVBoxLayout(this);
        Rows->setContentsMargins(8, 0, 8, 0);
        Rows->setSpacing(24);
        auto *Header = new QHBoxLayout;
        Rows->addLayout(Header);
        Header->setSpacing(8);
        auto *Heading = new QVBoxLayout;
        Heading->setSpacing(4);
        Header->addLayout(Heading, 1);
        auto *Title = new QLabel(tr("연결 관리"));
        Title->setFont(fm::style::pixelFont(font(), 20));
        Heading->addWidget(Title);
        Heading->addWidget(note(tr("등록한 서버는 파일 패널, 터미널, HyperEditor, HyperCompare에서 함께 사용합니다.")));
        auto *New = button("add", tr("연결 추가(&N)"));
        New->setProperty("hc.settings.aliases",
                         QStringList{"ssh", "sftp", "ftp", "터미널", "지문", "비밀번호", "경유", "키 파일"});
        fm::style::setButtonRole(New, fm::style::ButtonRole::Primary);
        duplicate_ = button("clone", tr("복제"));
        duplicate_->setFixedWidth(qMax(64, duplicate_->fontMetrics().horizontalAdvance(duplicate_->text()) + 32));
        delete_ = button("remove", tr("삭제(&D)"));
        auto *Import = button("import", tr("가져오기(&I)…"));
        for (auto *B : {New, duplicate_, delete_, Import})
            Header->addWidget(B, 0, Qt::AlignTop);
        auto *Body = new QHBoxLayout;
        Rows->addLayout(Body, 1);
        Body->setSpacing(16);
        list_ = new fm::ui::Card;
        editor_ = new fm::ui::Card;
        editor_->setMinimumWidth(416);
        Body->addWidget(list_, 1);
        Body->addWidget(editor_);
        auto *Layout = new QVBoxLayout(list_);
        Layout->setContentsMargins(0, 8, 0, 0);
        Layout->setSpacing(8);
        auto *Search = new QHBoxLayout;
        Search->setContentsMargins(16, 0, 16, 0);
        filter_ = new fm::ui::SearchField;
        filter_->setPlaceholderText(tr("이름 · 주소 · 사용자로 찾기"));
        filter_->setAccessibleName(filter_->placeholderText());
        Search->addWidget(filter_);
        Layout->addLayout(Search);
        tree_ = new fm::ui::DetailTree;
        tree_->setObjectName("remote.list");
        tree_->setAccessibleName(tr("연결 목록"));
        tree_->setFrameShape(QFrame::NoFrame);
        tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
        tree_->setIconSize({16, 16});
        tree_->setHeaderLabels({tr("이름 / 주소"), tr("인증"), tr("상태")});
        tree_->setIndentation(28);
        tree_->header()->setProperty("fmDetailHeader", true);
        tree_->setItemDelegateForColumn(0, new DetailDelegate(tree_));
        tree_->header()->setStretchLastSection(false);
        tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree_->header()->setMinimumSectionSize(96);
        tree_->setColumnWidth(1, 104);
        tree_->setColumnWidth(2, 120);
        Layout->addWidget(tree_, 1);
        auto *Right = new QVBoxLayout(editor_);
        Right->setContentsMargins(8, 8, 8, 0);
        tabs_ = new fm::ui::DetailTabs;
        tabs_->setAccessibleName(tr("연결 편집"));
        Right->addWidget(tabs_);
        makeTabs();
        connect(New, &QPushButton::clicked, this, &Connections::Add);
        connect(duplicate_, &QPushButton::clicked, this, [this] {
            auto Copy = profiles::Clone(item(current_));
            Copy["name"] = Copy["name"].toString() + tr(" 복사본");
            append(Copy);
        });
        connect(delete_, &QPushButton::clicked, this, &Connections::remove);
        connect(Import, &QPushButton::clicked, this, &Connections::importFile);
        connect(filter_, &QLineEdit::textChanged, this, [this] { refresh(current_); });
        connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *Row) {
            if (Row && Row->data(0, Qt::UserRole).isValid())
                select(Row->data(0, Qt::UserRole).toString());
        });
        connect(tabs_, &QTabWidget::currentChanged, this, [this] { inspect(); });
    }
    QGridLayout *Connections::tab(QString Title)
    {
        auto *Scroll = new QScrollArea;
        Scroll->setFrameShape(QFrame::NoFrame);
        Scroll->setWidgetResizable(true);
        auto *Page = new QWidget;
        Scroll->setWidget(Page);
        Page->setAutoFillBackground(false);
        Scroll->viewport()->setAutoFillBackground(false);
        tabs_->addTab(Scroll, Title);
        auto *Grid = new QGridLayout(Page);
        Grid->setContentsMargins(8, 16, 8, 16);
        Grid->setHorizontalSpacing(16);
        Grid->setVerticalSpacing(8);
        Grid->setColumnMinimumWidth(0, 128);
        Grid->setColumnStretch(1, 1);
        Grid->setAlignment(Qt::AlignTop);
        return Grid;
    }
    void Connections::field(QGridLayout *Grid, QString Label, QString Key, QWidget *Control)
    {
        fields_[Key] = Control;
        Control->setObjectName("remote." + Key);
        Control->setAccessibleName(QString(Label).remove('&'));
        const int Row = Grid->count() ? Grid->rowCount() : 0;
        if (auto *Check = qobject_cast<QCheckBox *>(Control))
        {
            Check->setText(Label);
            Check->setMinimumHeight(24);
            connect(Check, &QCheckBox::toggled, this, [this, Key](bool On) { edit(Key, On); });
        }
        else
        {
            auto *L = fm::ui::labelTone(new QLabel(Label), Token::Fg2);
            L->setBuddy(Control);
            Grid->addWidget(L, Row, 0);
            if (auto *Input = qobject_cast<QLineEdit *>(Control))
                connect(Input, &QLineEdit::textEdited, this, [this, Key](QString Value) { edit(Key, Value); });
            if (auto *Spin = qobject_cast<QSpinBox *>(Control))
            {
                Spin->setFixedHeight(32);
                connect(Spin, &QSpinBox::valueChanged, this, [this, Key](int Value) { edit(Key, Value); });
            }
            if (auto *C = qobject_cast<QComboBox *>(Control))
            {
                connect(C, &QComboBox::activated, this, [this, C, Key](int Index) {
                    if (Key == "folder" && Index == C->count() - 1)
                    {
                        auto Name = QInputDialog::getText(this, tr("새 묶음"), tr("묶음 이름")).trimmed();
                        if (Name.size() > 255)
                        {
                            MessageDialog::warning(this, tr("새 묶음"), tr("묶음 이름을 255자 이내로 입력하세요."));
                            select(current_);
                            return;
                        }
                        if (Name.isEmpty())
                        {
                            select(current_);
                            return;
                        }
                        Index = C->findText(Name);
                        if (Index < 0 || Index == C->count() - 1)
                        {
                            auto Groups = draft_["folders"].toArray();
                            auto Id = profiles::NewId();
                            Groups.append(QJsonObject{
                                {"id", Id}, {"parent", QJsonValue::Null}, {"order", Groups.size()}, {"name", Name}});
                            draft_["folders"] = Groups;
                            edit("folder", Id);
                            refresh(current_);
                            return;
                        }
                    }
                    auto V = C->itemData(Index);
                    edit(Key, V.isValid() ? QJsonValue::fromVariant(V) : QJsonValue(QJsonValue::Null));
                    if (Key == "folder")
                        refresh(current_);
                });
            }
        }
        Grid->addWidget(Control, Row, 1);
    }
    void Connections::makeTabs()
    {
        auto *General = tab(tr("일반"));
        field(General, tr("이름(&M)"), "name", new QLineEdit);
        field(General, tr("방식(&T)"), "type", combo({"SFTP · SSH"}, {"sftp"}));
        field(General, tr("서버 주소(&H)"), "host", new QLineEdit);
        auto *Port = new QSpinBox;
        Port->setRange(1, 65535);
        Port->setFixedWidth(96);
        Port->setButtonSymbols(QAbstractSpinBox::NoButtons);
        field(General, tr("포트(&P)"), "port", Port);
        field(General, tr("사용자(&U)"), "user", new QLineEdit);
        field(General, tr("시작 폴더(&F)"), "start", new QLineEdit);
        field(General, tr("경유 서버(&V)"), "jumpId", combo({}));
        auto *Groups = combo({});
        field(General, tr("묶음(&G)"), "folder", Groups);
        test_ = button("test", tr("연결 시험(&E)"));
        connect(test_, &QPushButton::clicked, this, &Connections::test);
        auto *TestLine = new QHBoxLayout;
        TestLine->setContentsMargins(0, 8, 0, 0);
        TestLine->addWidget(test_);
        TestLine->addStretch();
        General->addLayout(TestLine, 8, 1);
        result_ = note({});
        result_->setAccessibleName(tr("연결 시험 결과"));
        result_->setObjectName("remote.result");
        result_->setTextInteractionFlags(Qt::TextSelectableByKeyboard | Qt::TextSelectableByMouse);
        fm::ui::labelTone(result_, Token::Fg, true);
        result_->setProperty("hc.settings.help", false);
        resultInfo_ = note({});
        resultInfo_->setObjectName("remote.resultDetails");
        resultInfo_->setTextInteractionFlags(Qt::TextSelectableByKeyboard | Qt::TextSelectableByMouse);
        auto *Summary = new QGridLayout;
        Summary->setHorizontalSpacing(8);
        Summary->setVerticalSpacing(4);
        resultDot_ = new QLabel;
        Summary->addWidget(resultDot_, 0, 0, Qt::AlignVCenter);
        Summary->addWidget(result_, 0, 1);
        Summary->addWidget(resultInfo_, 1, 0, 1, 2);
        Summary->setColumnStretch(1, 1);
        General->addLayout(Summary, 9, 1);

        auto *Auth = tab(tr("인증"));
        auto *Order = fm::ui::labelTone(new QLabel(tr("위에서부터 차례로 시도합니다.")), Token::Fg2);
        Order->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        Auth->addWidget(Order, 0, 0, 1, 2);
        methods_ = new QListWidget;
        methods_->setObjectName("remote.auth");
        methods_->setAccessibleName(tr("인증 순서"));
        methods_->setItemDelegate(new DetailDelegate(methods_));
        auto *MethodsCard = new fm::ui::Card;
        MethodsCard->setFixedHeight(170);
        auto *Contents = new QVBoxLayout(MethodsCard);
        Contents->setContentsMargins(0, 0, 0, 0);
        methods_->setFrameShape(QFrame::NoFrame);
        methods_->viewport()->setAutoFillBackground(false);
        Contents->addWidget(methods_);
        methods_->setIconSize({16, 16});
        Auth->addWidget(MethodsCard, 1, 0, 1, 2);
        auto *Buttons = new QHBoxLayout;
        Buttons->setSpacing(8);
        Buttons->setContentsMargins(0, 0, 0, 16);
        Auth->addLayout(Buttons, 2, 0, 1, 2);
        for (int Delta : {-1, 1})
        {
            auto *Move = button(Delta < 0 ? "up" : "down", Delta < 0 ? tr("위로") : tr("아래로"));
            Move->setFixedWidth(qMax(64, Move->fontMetrics().horizontalAdvance(Move->text()) + 32));
            Buttons->addWidget(Move);
            connect(Move, &QPushButton::clicked, this, [this, Delta] {
                int Row = methods_->currentRow(), Next = Row + Delta;
                if (Row < 0 || Next < 0 || Next >= methods_->count())
                    return;
                methods_->insertItem(Next, methods_->takeItem(Row));
                methods_->setCurrentRow(Next);
                saveAuth();
            });
        }
        auto *Browse = button("key", tr("키 추가…"));
        Buttons->addWidget(Browse);
        Buttons->addStretch();
        connect(Browse, &QPushButton::clicked, this, [this] {
            auto Path = QFileDialog::getOpenFileName(this, tr("OpenSSH 키 파일"));
            if (Path.isEmpty())
                return;
            if (Path.endsWith(".ppk", Qt::CaseInsensitive))
            {
                MessageDialog::warning(this, tr("키 파일"), PpkNotice());
                return;
            }
            for (int N = 0; N < methods_->count(); ++N)
            {
                auto *Row = methods_->item(N);
                if (Row->data(Qt::UserRole).toJsonObject()["path"].toString().compare(Path, Qt::CaseInsensitive) == 0)
                {
                    Row->setCheckState(Qt::Checked);
                    methods_->setCurrentRow(N);
                    return;
                }
            }
            auto Items = item(current_)["auth"].toArray();
            Items.append(QJsonObject{{"kind", "key"}, {"path", Path}});
            auth(Items);
            saveAuth();
        });
        connect(methods_, &QListWidget::itemChanged, this, [this] {
            if (!loading_)
                saveAuth();
        });
        auto Remember = [this] {
            return combo({tr("매번 묻기"), tr("연결을 닫을 때까지"), tr("Windows 계정으로 저장")},
                         {"ask", "session", "windows"});
        };
        field(Auth, tr("비밀번호"), "remember.password", Remember());
        field(Auth, tr("키 비밀번호"), "remember.passphrase", Remember());
        field(Auth, tr("서버에서 내 키 사용 허용"), "agentForward", new QCheckBox);
        Auth->addWidget(note(tr("켜면 이 서버의 관리자가 연결된 동안 내 키로 다른 서버에 로그인할 수 있습니다.")), 6, 1, Qt::AlignTop);
        auto *Terminal = tab(tr("터미널"));
        field(Terminal, tr("글꼴"), "terminal.font",
              combo(QStringList{tr("파일 목록 글꼴 따름")} + QFontDatabase::families(), {"panel"}));
        field(Terminal, tr("색"), "terminal.colors",
              combo({tr("HC 테마 따름"), tr("라이트"), tr("다크")}, {"theme", "light", "dark"}));
        field(Terminal, tr("터미널 종류"), "terminal.term", new QLineEdit);
        auto *Lines = new QSpinBox;
        Lines->setRange(0, 1000000);
        Lines->setGroupSeparatorShown(true);
        Lines->setFixedWidth(120);
        Lines->setButtonSymbols(QAbstractSpinBox::NoButtons);
        field(Terminal, tr("되돌려 볼 줄"), "terminal.scrollback", Lines);
        auto *Command = new QLineEdit;
        Command->setPlaceholderText(tr("비워 두면 기본 셸"));
        Command->setToolTip(tr("비밀번호나 토큰을 입력하지 마세요."));
        field(Terminal, tr("시작 명령"), "terminal.startCommand", Command);
        field(Terminal, tr("파일 패널의 폴더에서 시작"), "terminal.panelCwd", new QCheckBox);
        field(Terminal, tr("여러 줄을 붙여 넣기 전에 확인"), "terminal.confirmMultiline", new QCheckBox);
        field(Terminal, tr("셸이 끝나면 탭 닫기"), "terminal.closeOnExit", new QCheckBox);
        field(Terminal, tr("클립보드 쓰기"), "terminal.clipboardWrite",
              combo({tr("서버가 요청하면 묻기"), tr("허용"), tr("거절")}, {"ask", "allow", "deny"}));
        Terminal->addWidget(
            note(tr("서버의 프로그램이 이 PC의 클립보드를 바꾸려 할 때 적용합니다. 읽기 요청은 항상 거절합니다.")), 9, 1);
        auto *Advanced = tab(tr("고급"));
        field(Advanced, tr("파일 이름 문자"), "advanced.charset",
              combo({"UTF-8", "EUC-KR", "Shift_JIS", "GB18030", "ISO-8859-1"}));
        field(Advanced, tr("동시 전송"), "advanced.parallel",
              numbers({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, tr("%1개")));
        field(Advanced, tr("응답 확인 간격"), "advanced.keepAliveSec", numbers({10, 15, 30, 60, 120, 300}, tr("%1초")));
        field(Advanced, tr("자동으로 닫기"), "advanced.idleMin",
              numbers({1, 5, 10, 15, 30, 60, 120}, tr("%1분 동안 쓰지 않으면")));
        field(Advanced, tr("수정한 날짜 유지"), "advanced.preserveMtime", new QCheckBox);
        field(Advanced, tr("전송 데이터 압축"), "advanced.compress", new QCheckBox);
        field(Advanced, tr("비교할 때 서버에서 해시 계산"), "advanced.serverHash", new QCheckBox);
        field(Advanced, tr("오래된 암호화 방식 허용"), "advanced.legacySignatures", new QCheckBox);
        Advanced->addWidget(note(tr("SHA-1 서명만 지원하는 오래된 서버에 연결할 때만 켜세요.")), 8, 1);
        Advanced->setRowMinimumHeight(9, 12);
        Advanced->addWidget(fm::ui::labelTone(new QLabel(tr("서버 지문")), Token::Fg2), 10, 0);
        auto *Info = new QHBoxLayout;
        trust_ = note({});
        trust_->setObjectName("remote.trust");
        trust_->setAccessibleName(tr("서버 지문"));
        fm::ui::labelTone(trust_,Token::Fg,true);
        Info->addWidget(trust_, 1);
        forget_ = button("forget", tr("지우기"));
        forget_->setAccessibleName(tr("서버 지문 지우기"));
        forget_->setFont(fm::style::pixelFont(font(), 12));
        forget_->setFixedSize(forget_->fontMetrics().horizontalAdvance(forget_->text()) + 16, 24);
        Info->addWidget(forget_);
        Advanced->addLayout(Info, 10, 1);
        connect(forget_, &QPushButton::clicked, this,
                [this] { ForgetTrust(this, connection(), current_, [this] { inspect(); }); });
    }

    QJsonObject Connections::item(QString Id) const
    {
        return lookup(draft_, Id);
    }
    void Connections::Load(QJsonObject Section)
    {
        if (Section.isEmpty())
            Section = profiles::Defaults();
        draft_ = saved_ = Section;
        inactive_.clear();
        setEnabled(Section["version"] == 1);
        refresh(current_);
    }
    QString Connections::FocusInvalid()
    {
        for (auto V : draft_["items"].toArray())
        {
            const auto I = V.toObject();
            if (I["type"] != "sftp")
                continue;
            const auto Id = I["id"].toString();
            auto Focus = [&](QString Key, QString Reason) {
                filter_->clear();
                tabs_->setCurrentIndex(0);
                refresh(Id);
                auto *Control = Key == "auth" ? static_cast<QWidget *>(methods_) : fields_.value(Key);
                if (Key == "auth")
                    tabs_->setCurrentIndex(1);
                else if (Key.startsWith("terminal."))
                    tabs_->setCurrentIndex(2);
                else if (Key.startsWith("advanced."))
                    tabs_->setCurrentIndex(3);
                if (Control)
                {
                    Control->setFocus(Qt::OtherFocusReason);
                    if (auto *Input = qobject_cast<QLineEdit *>(Control))
                        Input->selectAll();
                }
                return tr("%1 · %2").arg(editor_->title(), Reason);
            };
            using namespace profiles::detail;
            if (!text(I["name"]))
                return Focus("name", tr("연결 이름을 1~255자로 입력하세요."));
            if (!host(I["host"]))
                return Focus("host", tr("서버 주소를 확인하세요. 포트는 별도 칸에 입력하세요."));
            if (!range(I["port"], 1, 65535))
                return Focus("port", tr("포트는 1~65535 사이로 입력하세요."));
            if (!text(I["user"]))
                return Focus("user", tr("사용자 이름을 1~255자로 입력하세요."));
            if (!I["start"].toString().startsWith('/'))
                return Focus("start", tr("시작 폴더는 /로 시작해야 합니다."));
            QSet<QString> Seen;
            for (auto Next = Id; !Next.isEmpty();)
            {
                if (Seen.contains(Next))
                    return Focus("jumpId", tr("경유 서버가 순환합니다. 다른 경유 서버를 선택하세요."));
                if (Seen.size() >= 16)
                    return Focus("jumpId", tr("경유 서버를 포함해 16개까지만 연결할 수 있습니다."));
                Seen.insert(Next);
                auto Hop = item(Next);
                if (Hop.isEmpty() || Hop["type"] != "sftp")
                    return Focus("jumpId", tr("등록된 경유 서버를 선택하세요."));
                Next = Hop["jumpId"].toString();
            }
            if (I["auth"].toArray().isEmpty())
                return Focus("auth", tr("인증 방법을 한 가지 이상 선택하세요."));
            if (I["auth"].toArray().size() > 16)
                return Focus("auth", tr("인증 방법을 16개 이하로 줄이세요."));
            if (!text(I["terminal"].toObject()["term"]))
                return Focus("terminal.term", tr("터미널 종류를 입력하세요."));
            if (!profiles::detail::item(I))
                return Focus("advanced.charset", tr("지원하는 파일 이름 문자 인코딩을 선택하세요."));
        }
        return {};
    }

    void Connections::Committed()
    {
        const auto Previous = saved_;
        saved_ = draft_;
        if (Previous == saved_)
            return;
        // Only the broker opens the vault. Its absence avoids starting a
        // broker just to save a draft on a PC with no persisted credentials.
        const auto Root = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        const auto Vault =
            Root + "/HyperCommander/" + hc::ipc::Digest({hc::ipc::Canonical(config_)}) + "/remote/secrets.v1";
        if (broker_ || QFileInfo::exists(Vault))
        {
            for (auto V : Previous["items"].toArray())
            {
                auto Before = V.toObject();
                if (Before["type"] != "sftp")
                    continue;
                auto Id = Before["id"].toString();
                auto After = item(Id);
                auto Forget = [&](QString Purpose) {
                    // OK closes the settings page immediately. Keep the client
                    // alive until the broker reports success or failure.
                    Request R{"secret.forget", Id, 0, 30000, {{1, Purpose}}};
                    if (broker_)
                    {
                        broker_(R, [](const Frame &) {});
                        return;
                    }
                    auto C = connection();
                    auto *Done = new QFutureWatcher<Frame>(qApp);
                    QPointer<QWidget> Parent = window()->parentWidget();
                    connect(Done, &QFutureWatcher<Frame>::finished, Done, [C, Done, Parent] {
                        Done->deleteLater();
                        if (Done->result().kind_ != Kind::Response)
                            MessageDialog::warning(Parent, tr("연결 관리"), tr("저장된 비밀번호를 지우지 못했습니다."));
                    });
                    Done->setFuture(C->Submit(R).result_);
                };
                if (After.isEmpty())
                    Forget("");
                else
                    for (QString Key : {"password", "passphrase"})
                        if (Before["remember"].toObject()[Key] == "windows" &&
                            After["remember"].toObject()[Key] != "windows")
                            Forget(Key);
            }
        }
        inspect();
    }
    void Connections::Add()
    {
        append(profiles::NewItem("", "", ""));
    }
    void Connections::append(QJsonObject Item)
    {
        auto Items = draft_["items"].toArray();
        Item["order"] = Items.size();
        Items.append(Item);
        draft_["items"] = Items;
        filter_->clear();
        tabs_->setCurrentIndex(0);
        refresh(Item["id"].toString());
        fields_["name"]->setFocus();
        static_cast<QLineEdit *>(fields_["name"])->selectAll();
        emit Changed();
    }
    void Connections::remove()
    {
        auto Items = draft_["items"].toArray();
        int Index = -1;
        for (int N = 0; N < Items.size(); ++N)
        {
            auto I = Items.at(N).toObject();
            if (I["jumpId"] == current_)
            {
                MessageDialog::warning(this, tr("연결 관리"),
                                       tr("다른 연결의 경유 서버입니다. 경유 서버를 먼저 변경하세요."));
                return;
            }
            if (I["id"] == current_)
                Index = N;
        }
        if (Index < 0)
            return;
        inactive_.remove(current_);
        Items.removeAt(Index);
        draft_["items"] = Items;
        refresh({});
        emit Changed();
    }

    void Connections::refresh(QString Preferred)
    {
        QSignalBlocker Block(tree_);
        tree_->clear();
        auto Items = profiles::Sorted(draft_["items"].toArray());
        QMap<QString, QTreeWidgetItem *> Groups;
        QTreeWidgetItem *Current = nullptr;
        for (auto Group : profiles::Sorted(draft_["folders"].toArray()))
        {
            auto *Row = new QTreeWidgetItem(tree_, {Group["name"].toString()});
            Row->setFlags(Qt::ItemIsEnabled);
            Row->setFirstColumnSpanned(true);
            Row->setExpanded(true);
            Row->setHidden(true);
            Groups.insert(Group["id"].toString(), Row);
        }
        int Count = 0;
        for (auto I : Items)
        {
            if (I["type"] != "sftp")
                continue;
            ++Count;
            auto Id = I["id"].toString();
            auto Name = I["name"].toString();
            auto Address = address(draft_, I);
            if (!(Name + " " + Address).contains(filter_->text().trimmed(), Qt::CaseInsensitive))
                continue;
            auto *Group = Groups.value(I["folder"].toString());
            auto *Row = Group ? new QTreeWidgetItem(Group) : new QTreeWidgetItem(tree_);
            if (Group)
                Group->setHidden(false);
            if (!Current || Id == Preferred)
                Current = Row;
            Row->setText(0, Name.isEmpty() ? tr("새 연결") : Name);
            Row->setIcon(0,
                         fm::style::glyphIcon(fm::style::Glyph::Server, fm::style::themeColorsFor(tree_)[Token::Fg2], 16));
            Row->setData(0, Qt::UserRole, Id);
            Row->setData(0, DetailDelegate::Detail, Address);
            Row->setData(0, Qt::AccessibleDescriptionRole, Address);
            Row->setToolTip(0, Qt::convertFromPlainText(Name + "\n" + Address));
            Row->setText(1, method(I));
            for (int C : {1, 2})
                Row->setFont(C, fm::style::pixelFont(font(), 12));
            setStatus(Row, testStatus_.value(Id, status_.value(Id, tr("연결 안 됨"))));
        }
        list_->setTitle(tr("연결 %1개").arg(Count));
        if (Preferred.isEmpty())
        {
            QTreeWidgetItemIterator Visible(tree_,
                                            QTreeWidgetItemIterator::NotHidden | QTreeWidgetItemIterator::Selectable);
            Current = *Visible;
        }
        tree_->setCurrentItem(Current);
        select(Current ? Current->data(0, Qt::UserRole).toString() : QString{});
    }
    void Connections::Status(QString Id, QString State)
    {
        status_[Id] = State;
        showStatus(Id);
    }
    void Connections::showStatus(const QString &Id)
    {
        const auto State = testStatus_.value(Id, status_.value(Id, tr("연결 안 됨")));
        for (QTreeWidgetItemIterator It(tree_); *It; ++It)
            if ((*It)->data(0, Qt::UserRole) == Id)
                setStatus(*It, State);
    }
    void Connections::select(QString Id)
    {
        QScopedValueRollback Guard(loading_, true);
        current_ = Id;
        const auto I = item(Id);
        editor_->setEnabled(!I.isEmpty());
        duplicate_->setEnabled(!I.isEmpty());
        delete_->setEnabled(!I.isEmpty());
        editor_->setTitle(I.isEmpty()                      ? tr("연결 관리")
                          : I["name"].toString().isEmpty() ? tr("새 연결")
                                                           : I["name"].toString());
        result_->clear();
        resultInfo_->clear();
        resultDot_->clear();
        result_->setToolTip({});
        auto *Groups = static_cast<QComboBox *>(fields_["folder"]);
        Groups->clear();
        Groups->addItem("");
        for (auto G : profiles::Sorted(draft_["folders"].toArray()))
            Groups->addItem(G["name"].toString(), G["id"].toString());
        Groups->insertSeparator(Groups->count());
        Groups->addItem(tr("새 묶음…"));
        auto *Jump = static_cast<QComboBox *>(fields_["jumpId"]);
        Jump->clear();
        Jump->addItem(tr("사용 안 함"));
        for (auto J : profiles::Sorted(draft_["items"].toArray()))
            if (J["type"] == "sftp" && J["id"] != Id)
                Jump->addItem(J["name"].toString(), J["id"].toString());
        for (auto K : fields_.keys())
        {
            auto *W = fields_[K];
            const auto V = K.contains('.') ? I.value(K.section('.', 0, 0)).toObject().value(K.section('.', 1)) : I.value(K);
            if (auto *Input = qobject_cast<QLineEdit *>(W))
                Input->setText(V.toString());
            if (auto *Check = qobject_cast<QCheckBox *>(W))
                Check->setChecked(V.toBool());
            if (auto *Spin = qobject_cast<QSpinBox *>(W))
                Spin->setValue(V.toInt());
            if (auto *C = qobject_cast<QComboBox *>(W))
            {
                int N = C->findData(V.toVariant());
                if (N < 0 && !V.isNull() && !V.isUndefined())
                {
                    C->addItem(V.toVariant().toString(), V.toVariant());
                    N = C->count() - 1;
                }
                C->setCurrentIndex(qMax(0, N));
            }
        }
        auth(I["auth"].toArray());
        inspect();
    }
    void Connections::edit(QString Path, QJsonValue Value)
    {
        if (loading_ || current_.isEmpty())
            return;
        auto Items = draft_["items"].toArray();
        for (int N = 0; N < Items.size(); ++N)
        {
            auto I = Items.at(N).toObject();
            if (I["id"] != current_)
                continue;
            auto K = Path.section('.', 0, 0);
            if (Path.contains('.'))
            {
                auto Group = I[K].toObject();
                Group[Path.section('.', 1)] = Value;
                Value = Group;
            }
            if (I[K] == Value)
                return;
            I[K] = Value;
            Items.replace(N, I);
            draft_["items"] = Items;
            result_->clear();
            resultInfo_->clear();
            resultDot_->clear();
            result_->setToolTip({});
            if (auto *Row = tree_->currentItem())
            {
                auto Name = I["name"].toString();
                editor_->setTitle(Name.isEmpty() ? tr("새 연결") : Name);
                Row->setText(0, editor_->title());
                const auto Address = address(draft_, I);
                Row->setData(0, Qt::AccessibleDescriptionRole, Address);
                Row->setToolTip(0, Qt::convertFromPlainText(Name + "\n" + Address));
                Row->setText(1, method(I));
                Row->setData(0, DetailDelegate::Detail, Address);
            }
            emit Changed();
            return;
        }
    }
    void Connections::auth(const QJsonArray &Methods)
    {
        QSignalBlocker Guard(methods_);
        methods_->clear();
        bool HasAgent = false, HasPassword = false;
        auto Add = [&](QJsonObject Method, bool Active, int Position = -1) {
            auto Kind = Method["kind"].toString();
            bool Agent = Kind == "agent", Key = Kind == "key";
            if ((Agent && HasAgent) || (!Key && !Agent && HasPassword))
                return;
            if (Agent)
                HasAgent = true;
            if (!Agent && !Key)
            {
                HasPassword = true;
                Method = QJsonObject{{"kind", "password"}};
            }
            auto *Row = new QListWidgetItem(Agent ? "ssh-agent" : Key ? tr("키 파일") : tr("비밀번호 · 일회용 코드"));
            methods_->insertItem(Position < 0 ? methods_->count() : Position, Row);
            Row->setData(Qt::UserRole, Method);
            Row->setCheckState(Active ? Qt::Checked : Qt::Unchecked);
            Row->setIcon(fm::style::glyphIcon(Agent ? fm::style::Glyph::Key
                                              : Key ? fm::style::Glyph::File
                                                    : fm::style::Glyph::Lock,
                                              fm::style::themeColorsFor(methods_)[Token::Fg2], 16, Qt::transparent));
            auto Detail = Agent ? agent_
                          : Key ? QDir::toNativeSeparators(Method["path"].toString())
                                : tr("서버가 요청할 때 입력");
            Row->setData(DetailDelegate::Detail, Detail);
            Row->setData(Qt::AccessibleDescriptionRole, Detail);
            Row->setToolTip(Qt::convertFromPlainText(Detail));
        };
        for (auto M : Methods)
            Add(M.toObject(), true);
        const auto Inactive = inactive_.value(current_);
        for (auto It = Inactive.cbegin(); It != Inactive.cend(); ++It)
            Add(It.value(), false, It.key());
        if (!HasAgent)
            Add({{"kind", "agent"}}, false);
        if (!HasPassword)
            Add({{"kind", "password"}}, false);
    }
    void Connections::saveAuth()
    {
        QJsonArray Methods;
        inactive_[current_].clear();
        for (int N = 0; N < methods_->count(); ++N)
        {
            auto *Row = methods_->item(N);
            auto M = Row->data(Qt::UserRole).toJsonObject();
            if (Row->checkState() != Qt::Checked)
            {
                inactive_[current_].insert(N, M);
                continue;
            }
            Methods.append(M);
            if (M["kind"] == "password")
                Methods.append(QJsonObject{{"kind", "keyboardInteractive"}});
        }
        edit("auth", Methods);
    }
    std::shared_ptr<Client> Connections::connection()
    {
        if (!client_)
            client_ = std::make_shared<Client>(config_);
        return client_;
    }
    void Connections::inspect()
    {
        const auto Serial = ++inspection_;
        trust_->clear();
        trust_->setToolTip({});
        trust_->setAccessibleDescription({});
        forget_->setEnabled(false);
        if (current_.isEmpty())
            return;
        if (tabs_->currentIndex() == 1)
        {
            submit({"agent.list"}, [this, Serial](const Frame &F) {
                if (Serial != inspection_)
                    return;
                auto M = F.Fields();
                agent_ = F.kind_ == Kind::Error || M.value(1).toInteger() == 2
                             ? tr("응답 없음")
                             : tr("등록된 키 %1개").arg(M.value(2).toInteger());
                QSignalBlocker Guard(methods_);
                for (int N = 0; N < methods_->count(); ++N)
                {
                    auto *Row = methods_->item(N);
                    if (Row->data(Qt::UserRole).toJsonObject()["kind"] == "agent")
                    {
                        Row->setData(DetailDelegate::Detail, agent_);
                        Row->setData(Qt::AccessibleDescriptionRole, agent_);
                        Row->setToolTip(agent_);
                    }
                }
            });
        }
        if (tabs_->currentIndex() != 3)
            return;
        const auto Before = lookup(saved_, current_), After = item(current_);
        if (Before["host"] != After["host"] || Before["port"] != After["port"])
        {
            trust_->setText(tr("적용 후 확인"));
            return;
        }
        submit({"trust.get", current_}, [this, Serial](const Frame &F) {
            if (Serial != inspection_)
                return;
            QStringList Lines, Values;
            for (auto V : F.Fields().value(1).toArray())
            {
                auto M = V.toMap();
                auto Type = KeyType(M.value(1).toString());
                Values << M.value(2).toString();
                if (M.value(4).toInteger() == 2)
                    Lines << Type + " · " + QDir::toNativeSeparators(QDir::home().filePath(".ssh/known_hosts")) +
                                 tr(" (읽기 전용)");
                else
                {
                    auto When = M.value(3).toInteger();
                    Lines << (When ? tr("%1 · %2에 신뢰")
                                         .arg(Type, QDateTime::fromSecsSinceEpoch(When).date().toString(Qt::ISODate))
                                   : Type);
                    forget_->setEnabled(true);
                }
            }
            trust_->setText(F.kind_ == Kind::Error ? tr("확인 실패")
                            : Lines.isEmpty()      ? tr("저장된 지문 없음")
                                                   : Lines.join("\n"));
            trust_->setToolTip(Values.join("\n"));
            trust_->setAccessibleDescription(Values.join("\n"));
        });
    }
    void Connections::test()
    {
        if (testing_)
        {
            client_->Cancel(testing_);
            return;
        }
        const auto Id = current_;
        QJsonArray Chain;
        for (auto I : profiles::Chain(draft_, Id))
        {
            // A wire chain has no folders table. Do not transmit dangling group ids.
            I["folder"] = QJsonValue::Null;
            Chain.append(I);
        }
        const auto Original = item(Id);
        auto Data = QJsonDocument(Chain).toJson(QJsonDocument::Compact);
        if (Chain.isEmpty() || Data.size() > 256 * 1024)
        {
            result_->setText(tr("연결 설정과 경유 서버를 확인하세요."));
            return;
        }
        test_->setText(tr("시험 취소(&E)"));
        test_->setAccessibleName(tr("시험 취소"));
        result_->clear();
        resultInfo_->clear();
        resultDot_->clear();
        result_->setToolTip({});
        // A probe owns a temporary session. Keep live updates, including those for jump hosts.
        testStatus_[Id] = tr("연결 중…");
        showStatus(Id);
        submit({"test", Id, 0, 30000, {{1, Data}}}, [this, Id, Original](const Frame &F) {
            testing_ = 0;
            test_->setText(tr("연결 시험(&E)"));
            test_->setAccessibleName(tr("연결 시험"));
            const auto Probed = std::exchange(testStatus_, {});
            for (auto It = Probed.cbegin(); It != Probed.cend(); ++It)
                showStatus(It.key());
            if (current_ != Id || item(Id) != Original)
                return;
            auto M = F.Fields();
            const bool Ok = F.kind_ == Kind::Response;
            resultDot_->setPixmap(statusDot(this, Ok ? Token::Ok : Token::Danger));
            result_->setText(Ok ? (M.contains(8) ? tr("연결됨 · 응답 시간 %1 ms").arg(M.value(8).toInteger())
                                                 : tr("연결됨 · 연결에 %1 ms").arg(M.value(3).toInteger()))
                                : tr("연결 실패"));
            QStringList Details;
            if (!Ok)
                Details << M.value(2).toString();
            else if (M.contains(5) && M.contains(6) && M.contains(7))
            {
                if (M.value(5).toInteger())
                    Details << tr("SFTP 버전 %1").arg(M.value(5).toInteger());
                if (M.value(6).toInteger())
                    Details << tr("명령 실행 가능");
                if (!M.value(7).toString().isEmpty())
                    Details << tr("키 교환 %1").arg(M.value(7).toString());
            }
            else
                Details << M.value(2).toString() << M.value(4).toString();
            resultInfo_->setText(Details.join(" · "));
            result_->setToolTip(M.value(1).toString());
        });
    }
    void Connections::SessionUpdate(QString Id, const Frame &F)
    {
        const auto M = F.Fields();
        if (!Id.isEmpty() && (F.kind_ == Kind::Response || F.kind_ == Kind::Error))
        {
            Status(Id, F.kind_ == Kind::Response ? tr("연결됨") : tr("연결 안 됨"));
            return;
        }
        if (F.kind_ == Kind::Prompt)
            Status(M.value(3).toString(), tr("응답 필요"));
        if (F.kind_ != Kind::Event)
            return;
        if (M.value(1).toString() == "auth.waiting")
            Status(M.value(4).toString(), tr("응답 필요"));
        if (M.value(1).toString() == "auth.ready")
            Status(M.value(4).toString(), tr("연결 중…"));
    }

    void Connections::submit(Request R, ResultHandler Done)
    {
        if (broker_)
        {
            broker_(R, std::move(Done));
            return;
        }
        auto C = connection();
        if (R.op_ == "test")
            C->Retry();
        auto Call = C->Submit(R);
        if (R.op_ == "test")
            testing_ = Call.id_;
        Watch(
            this, C, Call, draft_, std::move(Done), [this, Probe = R.op_ == "test"](const Frame &F) {
                if (!Probe)
                    return SessionUpdate({}, F);
                const auto M = F.Fields();
                const auto Id = M.value(F.kind_ == Kind::Prompt ? 3 : 4).toString();
                if (F.kind_ == Kind::Prompt || M.value(1).toString() == "auth.waiting")
                    testStatus_[Id] = tr("응답 필요");
                else if (M.value(1).toString() == "auth.ready")
                    testStatus_[Id] = tr("연결 중…");
                else
                    return;
                showStatus(Id);
            },
            [this, C](QWidget *Owner, QString Target) {
                auto Before = lookup(saved_, Target), After = item(Target);
                if (Before["host"] != After["host"] || Before["port"] != After["port"])
                {
                    MessageDialog::warning(Owner, tr("서버 지문"), tr("연결 관리에서 저장된 주소와 포트를 확인하세요."));
                    return;
                }
                ForgetTrust(Owner, C, Target);
            });
    }
    void Connections::importFile()
    {
        auto Path = QFileDialog::getOpenFileName(this, tr("OpenSSH config 또는 HC 설정 파일"));
        if (Path.isEmpty())
            return;
        QFile File(Path);
        if (!File.open(QIODevice::ReadOnly) || File.size() > 4 * 1024 * 1024)
        {
            MessageDialog::warning(this, tr("가져오기"), tr("설정 파일을 읽을 수 없습니다."));
            return;
        }
        auto Items = Candidates(File.readAll(), QDir::homePath(), qEnvironmentVariable("USERNAME"));
        if (Items.isEmpty())
        {
            MessageDialog::warning(this, tr("가져오기"), tr("가져올 연결이 없습니다."));
            return;
        }
        QDialog D(this);
        D.setWindowTitle(tr("가져오기"));
        auto *Layout = new QVBoxLayout(&D);
        auto *List = new QListWidget;
        List->setAccessibleName(tr("가져올 연결"));
        Layout->addWidget(List);
        for (auto V : Items)
        {
            auto I = V.toObject();
            auto *Row = new QListWidgetItem(
                I["name"].toString() + " · " + I.value("user").toString(qEnvironmentVariable("USERNAME")) + "@" +
                    I.value("host").toString(I["name"].toString()) + ":" + QString::number(I.value("port").toInt(22)),
                List);
            Row->setCheckState(Qt::Checked);
        }
        auto *Mode = combo({tr("이름을 바꿔 추가"), tr("건너뛰기"), tr("기존 연결 덮어쓰기")});
        Mode->setAccessibleName(tr("같은 이름"));
        Layout->addWidget(new QLabel(Mode->accessibleName()));
        Layout->addWidget(Mode);
        auto *Buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        Buttons->button(QDialogButtonBox::Ok)->setText(tr("가져오기(&I)"));
        Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소(&C)"));
        connect(Buttons, &QDialogButtonBox::accepted, &D, &QDialog::accept);
        connect(Buttons, &QDialogButtonBox::rejected, &D, &QDialog::reject);
        hc::ui::ApplyDialogFrame(&D, Buttons);
        D.resize(512, 480);
        if (!D.exec())
            return;
        QJsonArray Pick;
        for (int N = 0; N < List->count(); ++N)
            if (List->item(N)->checkState() == Qt::Checked)
                Pick.append(Items.at(N));
        if (Pick.isEmpty())
            return;
        QStringList Issues;
        const bool Imported = Merge(draft_, Pick, Conflict(Mode->currentIndex()), &Issues);
        if (!Issues.isEmpty())
            MessageDialog::warning(this, tr("가져오지 못한 연결"), Issues.join("\n"));
        if (!Imported)
            return;
        inactive_.clear();
        filter_->clear();
        refresh({});
        emit Changed();
    }
} // namespace hc::remote::ui
