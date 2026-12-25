#pragma once

/// 모듈
#include "test.hpp"
#include "captureBoard.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/documentThemeAdapter.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/explorer/explorerModel.hpp"
#include "UniqueLibs/document/explorerPanel.hpp"
#include "UniqueLibs/document/search/documentSearchPanel.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/path/location.hpp"
#include "pluginHost/imageArchiveBroker.hpp"

/// 외부 라이브러리
#include "core/AppSettings.h"
#include "text/QTextView.h"
#include "text/ScintillaQtDirectBackend.h"
#include <Scintilla.h>
#include <fmdock/DockManager.h>
#include <fmdock/DockWidget.h>
#include <fmwidgets/StatusBand.h>

/// 플랫폼/프레임워크 헤더파일
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDirIterator>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTimer>
#include <QTreeView>
#include <QtTest>

namespace hc::remote::test
{
    // 문서 창의 탐색기에서 본 다른 PC. B 는 hc_remote_10b_tests 가 띄운 루프백 수신 프로그램이다.
    struct PeerTree
    {
        QString config_, root_;
        document::ExplorerPanel *panel_ = nullptr;
        QTreeView *tree_ = nullptr;
        document::explorer::OutsideProxy *view_ = nullptr;
        document::explorer::RemoteModel *remote_ = nullptr;
        std::function<void(QMessageBox *)> answer_ = [](QMessageBox *Question) { Question->defaultButton()->click(); };

        void Bind(QWidget &Window)
        {
            panel_ = Window.findChild<document::ExplorerPanel *>("documentExplorer");
            tree_ = panel_->Tree();
            remote_ = panel_->Remote();
            view_ = qobject_cast<document::explorer::OutsideProxy *>(tree_->model());
        }
        static bool Wait(const std::function<bool()> &Done, int Limit = 10000) { return QTest::qWaitFor(Done, Limit); }

        QStringList Log() const
        {
            QFile File(config_ + "/tree.log");
            return File.open(QIODevice::ReadOnly) ? QString::fromUtf8(File.readAll()).split('\n', Qt::SkipEmptyParts) : QStringList();
        }
        // 이 줄로 시작하는 기록의 수. 위치는 사람이 읽는 글자로 적혀 있다.
        int Count(const QString &Start, bool Whole = false) const
        {
            const auto Lines = Log();
            return int(std::ranges::count_if(Lines, [&](const QString &Line) { return Whole ? Line == Start : Line.startsWith(Start); }));
        }
        QString Plain(const QString &Path) const { return root_ + Path; }
        bool Send(const QString &Word) const
        {
            QSaveFile File(config_ + "/tree.cmd");
            if (!File.open(QIODevice::WriteOnly) || File.write(Word.toUtf8()) < 1 || !File.commit()) return false;
            return Wait([&] { return !QFileInfo::exists(config_ + "/tree.cmd"); }, 20000);
        }

        QString Uri(const QString &Path) const
        {
            auto At = *Parse(root_);
            for (const auto &Name : Path.split('/', Qt::SkipEmptyParts)) At = *Child(At, Name.toUtf8());
            return remote::Uri(At);
        }
        QModelIndex At(const QString &Path) const { return view_->FromRemote(remote_->Find(Uri(Path))); }
        QStringList Rows(const QString &Path) const
        {
            QStringList Result;
            const auto Above = remote_->Find(Uri(Path));
            for (int Row = 0; Above.isValid() && Row < remote_->rowCount(Above); ++Row) Result << remote_->index(Row, 0, Above).data().toString();
            return Result;
        }
        bool Has(const QString &Path, const QString &Name) const { return Rows(Path).contains(Name); }
        bool Loaded(const QString &Path) const
        {
            const auto Above = remote_->Find(Uri(Path));
            if (!Above.isValid() || !remote_->IsOpen(Above)) return false;
            for (int Row = 0; Row < remote_->rowCount(Above); ++Row)
                if (remote_->KindOf(remote_->index(Row, 0, Above)) == document::explorer::RemoteModel::Kind::Loading) return false;
            return true;
        }
        bool Expand(const QString &Path)
        {
            const auto Index = At(Path);
            if (Index.isValid()) tree_->expand(Index);
            if (Index.isValid() && Wait([&] { return Loaded(Path); })) return true;
            qWarning() << "not expanded" << Path << Index.isValid() << Rows(Path) << Rows(Path.section('/', 0, -2));
            return false;
        }
        QStringList Top() const
        {
            QStringList Result;
            for (int Row = 0; Row < view_->rowCount(tree_->rootIndex()); ++Row)
                if (const auto Index = view_->index(Row, 0, tree_->rootIndex()); view_->IsRemote(Index)) Result << Index.data().toString();
            return Result;
        }
        // 맨 위에 보이는 이 PC 의 드라이브 수
        int Drives() const
        {
            int Count = 0;
            for (int Row = 0; Row < view_->rowCount(tree_->rootIndex()); ++Row)
                if (const auto Index = view_->index(Row, 0, tree_->rootIndex()); !view_->IsRemote(Index) && !view_->IsGroup(Index)) ++Count;
            return Count;
        }
        // 실제로 뜨는 메뉴를 읽고, Choose 가 있으면 그 항목을 누른다. 확인 창에는 answer_ 가 답한다.
        QStringList Menu(const QString &Path, const QString &Choose = {}, bool *Enabled = nullptr, QPixmap *Shot = nullptr)
        {
            QStringList Texts;
            const auto Index = At(Path);
            if (!Index.isValid()) return Texts;
            tree_->setCurrentIndex(Index);
            tree_->scrollTo(Index);
            QTimer::singleShot(0, tree_, [&] {
                auto *Popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!Popup) return;
                QAction *Pick = nullptr;
                for (auto *Each : Popup->actions()) {
                    Texts << (Each->isSeparator() ? QStringLiteral("-") : Each->text());
                    if (!Choose.isEmpty() && Each->text().section('\t', 0, 0) == Choose) Pick = Each;
                }
                if (Enabled) *Enabled = Pick && Pick->isEnabled();
                if (Shot) {
                    Popup->setActiveAction(Pick);
                    *Shot = Popup->grab();
                } else if (Pick && !Enabled) {
                    QTimer::singleShot(0, this->panel_, [this] {
                        if (auto *Question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) answer_(Question);
                    });
                    Pick->trigger();
                }
                Popup->close();
            });
            tree_->customContextMenuRequested(tree_->visualRect(Index).center());
            return Texts;
        }
        // 새 항목이나 이름 바꾸기의 입력 칸에 글을 넣고 Enter 를 누른다.
        bool Type(const QString &Name) const
        {
            auto *Editor = tree_->viewport()->findChild<QLineEdit *>("explorerNameEditor");
            if (!Editor) return false;
            Editor->setText(Name);
            QTest::keyClick(Editor, Qt::Key_Return);
            return true;
        }
    };

    // B 의 휴지통에 들어간 이 시험의 항목. 확인한 뒤 그 항목만 지운다.
    inline QStringList Recycled(const QString &Path)
    {
        QStringList Result;
        const auto Native = QDir::toNativeSeparators(Path);
        QDirIterator Bins(Path.left(3) + "$Recycle.Bin", {"$I*"}, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        while (Bins.hasNext()) {
            QFile Record(Bins.next());
            if (Record.size() > 70000 || !Record.open(QIODevice::ReadOnly)) continue;
            const auto Bytes = Record.readAll();
            if (Bytes.size() > 28 && QString::fromUtf16(reinterpret_cast<const char16_t *>(Bytes.constData() + 28)).compare(Native, Qt::CaseInsensitive) == 0) Result << Record.fileName();
        }
        return Result;
    }
    inline void Forget(const QString &Record)
    {
        auto Item = Record;
        Item.replace(Item.lastIndexOf("$I"), 2, "$R");
        QFileInfo(Item).isDir() ? QDir(Item).removeRecursively() : QFile::remove(Item);
        QFile::remove(Record);
    }

    // HC 안의 HyperViewer. 연결은 HC 가 갖고, 뷰어는 HC 가 준 번호로 목록과 읽기만 부탁한다.
    inline int peerViewerTree(const PeerTree &Editor, const QString &LocalFile, const QString &Folder, const QString &File, const QString &Recovery, QPixmap *Shot = nullptr)
    {
        using namespace document;
        auto Broker = plugins::ImageArchiveBroker::Start();
        CHECK(Broker.HasValue());
        const auto Pipe = Broker.Value()->Endpoint();
        const auto Ask = [&](const QString &Op, qint64 Node) { return plugins::CallImageArchive(Pipe, {{"op", Op}, {"node", Node}}); };
        // 이 통로는 정한 프로세스에만 답한다.
        CHECK(!Ask("tree.places", 0).HasValue());
        Broker.Value()->BindClient(quint32(QCoreApplication::applicationPid()));
        qputenv("HC_IMAGE_ARCHIVE_BROKER", QJsonDocument(Pipe).toJson(QJsonDocument::Compact).toBase64());
        const auto Restore = qScopeGuard([] { qunsetenv("HC_IMAGE_ARCHIVE_BROKER"); });

        // 옆의 편집기 창은 감시를 이어 가므로, 뷰어가 처음에 물을 것만 센다.
        const auto Asked = [&] { return Editor.Count("fs.list\t" + Editor.root_, true) + Editor.Count("connect"); };
        const auto Before = Asked();
        DocumentWorkspaceWidget Window(Recovery, true);
        Window.resize(1440, 900);
        Window.show();
        PeerTree V;
        V.config_ = Editor.config_; V.root_ = Editor.root_;
        V.Bind(Window);
        // F3 의 탐색기는 옆 막대에 접혀 있다. 고정해서 편다.
        auto *Docks = Window.findChild<fm::dock::DockManager *>("documentDocks");
        auto *Tool = Docks ? Docks->findDockWidget("tool:explorer") : nullptr;
        CHECK(Tool && Tool->isAutoHidden() && Docks->setAutoHidden(Tool, false));
        CHECK(PeerTree::Wait([&] { return V.panel_->isVisible(); }));
        const auto Ready = [&](int At) { return Window.Snapshot()["documents"].toArray().at(At).toObject()["lifecycle"] == "ready"; };
        CHECK(!Window.Handle({{"action", "open"}, {"path", LocalFile}}).contains("error"));
        CHECK(PeerTree::Wait([&] { return Ready(0) && V.Top() == QStringList({"노트북", "작업실 PC"}); }));
        QTest::qWait(700);
        CHECK(Asked() == Before);
        CHECK((V.Expand({}) && V.Rows({}) == QStringList({"C:", "D:"}) && !V.remote_->Writable(V.root_)) || (qWarning() << V.Rows({}) << V.remote_->Writable(V.root_), false));
        CHECK(PeerTree::Wait([&] { return V.remote_->LinkOf(V.root_) == explorer::RemoteLink::Ready; }));
        CHECK(V.Expand("D:") && V.Expand(QStringLiteral("D:/프로젝트")) && V.Expand(Folder));
        CHECK((Shot ? V.Rows(Folder).size() == 7 : V.Rows(Folder) == Editor.Rows(Folder)) || (qWarning() << V.Rows(Folder), false));
        const auto Menu = V.Menu(Folder).join('\n');
        CHECK(Menu.contains(QStringLiteral("HyperEditor에서 폴더 열기")) && !Menu.contains(QStringLiteral("새 파일")) && !Menu.contains(QStringLiteral("이름 바꾸기")) && !Menu.contains(QStringLiteral("휴지통")));

        // 트리에서 연 문서는 HC 가 읽어 준다. 제목과 상태 줄의 위치도 같다.
        CHECK(!Window.Handle({{"action", "open"}, {"path", V.Uri(File)}}).contains("error"));
        if (!PeerTree::Wait([&] { return Ready(1); }, 15000)) {
            qWarning() << Window.Snapshot()["documents"];
            return 1;
        }
        CHECK(PeerTree::Wait([&] { return V.tree_->currentIndex() == V.At(File); }));
        auto *Where = Window.findChild<QLabel *>("status.serverPath");
        CHECK(Where && Where->toolTip().startsWith(QStringLiteral("작업실 PC D:\\")));
        if (Shot) {
            for (const auto *Name : {"tool:outline", "tool:bookTree"}) if (auto *Other = Docks->findDockWidget(Name); Other && !Other->isAutoHidden()) Other->toggleView(false);
            Window.resize(1440, 900);
            Docks->setAreaSize(Tool->dockArea(), Qt::Horizontal, 306);
            QTest::qWait(100);
            Window.resize(1440, 900 - (V.panel_->height() - 480));
            V.tree_->setFocus();
            QTest::qWait(300);
            *Shot = Window.grab(QRect(V.panel_->mapTo(&Window, QPoint()), V.panel_->size()));
            return 0;
        }

        // 폴더 번호로 파일을 열거나, 준 적 없는 번호로 묻지 못한다. 경로와 PC 를 적어 보내도 쓰지 않는다.
        const auto Places = Ask("tree.places", 0);
        CHECK(Places.HasValue());
        qint64 Root = 0;
        for (const auto &Each : Places.Value().json_["places"].toArray()) if (Each.toObject()["uri"] == V.root_) Root = Each.toObject()["node"].toInteger();
        CHECK(Root > 0 && Ask("tree.list", Root).HasValue());
        CHECK(!Ask("tree.open", Root).HasValue() && !Ask("tree.list", 1000000).HasValue() && !Ask("tree.open", 0).HasValue());
        CHECK(!plugins::CallImageArchive(Pipe, {{"op", "tree.list"}, {"node", 0}, {"path", V.Uri("D:")}, {"uri", V.Uri("D:")}}).HasValue());
        CHECK(!Ask("tree.remove", Root).HasValue());
        return 0;
    }

    inline int peerTreeSteps(PeerTree &T, const QString &Config, const QString &Drives, const QString &Local)
    {
        using namespace document;
        using explorer::RemoteLink;
        const auto Work = QStringLiteral("D:/프로젝트/납품"), File = Work + QStringLiteral("/변경 이력.md");
        QFile Source(Local + QStringLiteral("/설계 문서/main.cpp"));
        CHECK(QDir().mkpath(Local + QStringLiteral("/설계 문서")) && Source.open(QIODevice::WriteOnly) && Source.write("int main() {}\r\n") > 0);
        Source.close();

        // 미리 보기 도우미가 없는 시험이다. 시안처럼 소스만 본다.
        for (const auto *Key : {"markdown/editorMode", "markdown/viewerMode"}) AppSettings().setValue(Key, "source");
        DocumentWorkspaceWidget Window(Local + "/recovery", false);
        Window.resize(1440, 900);
        Window.show();
        T.Bind(Window);
        const auto State = [&](int At) { return Window.Snapshot()["documents"].toArray().at(At).toObject(); };
        const auto Setting = [&](bool Computers) { auto Now = T.panel_->CurrentSettings(); Now.showComputers_ = Computers; T.panel_->ApplySettings(Now); };

        // 테마를 바꾸면 머리줄 단추의 그림도 그 테마의 색으로 바뀐다.
        const auto Glyph = [&] { return T.panel_->findChild<QToolButton *>("explorerMore")->icon().pixmap(16, 16).toImage(); };
        const auto Light = Glyph();
        DocumentThemeAdapter::SetMode("dark");
        CHECK(PeerTree::Wait([&] { return Glyph() != Light; }));
        DocumentThemeAdapter::SetMode("light");
        CHECK(PeerTree::Wait([&] { return Glyph() == Light; }));

        // 열린 폴더가 없을 때와 내 PC 의 문서를 볼 때 모두 보이고, 보이는 것만으로 접속하지 않는다.
        CHECK(PeerTree::Wait([&] { return T.Top() == QStringList({"노트북", "작업실 PC"}); }));
        CHECK(T.panel_->findChild<QWidget *>("explorerPlacesHead")->isVisible());
        CHECK(!Window.Handle({{"action", "open"}, {"path", Source.fileName()}}).contains("error"));
        CHECK(PeerTree::Wait([&] { return State(0)["lifecycle"] == "ready" && T.panel_->CurrentMode() == ExplorerPanel::Mode::Document; }));
        CHECK(T.Top() == QStringList({"노트북", "작업실 PC"}));
        Setting(false);
        CHECK(T.Top().isEmpty());
        Setting(true);
        CHECK(T.Top() == QStringList({"노트북", "작업실 PC"}));
        QTest::qWait(700);
        CHECK(T.Log().isEmpty() && T.remote_->LinkOf(T.root_) == RemoteLink::Idle);

        // 펼칠 때 접속하고 그 PC 의 드라이브를 읽는다.
        CHECK(T.Expand({}));
        CHECK(T.Rows({}) == QStringList({"C:", "D:"}) && T.remote_->LinkOf(T.root_) == RemoteLink::Ready);
        CHECK(T.Count("connect") >= 1 && T.Count("fs.list\t" + T.root_, true) == 1);
        CHECK(T.Expand("D:") && T.Expand(QStringLiteral("D:/이름 시험")) && T.Expand(QStringLiteral("D:/이름 시험/100% #1 폴더")));
        CHECK(T.Rows(QStringLiteral("D:/이름 시험/100% #1 폴더")) == QStringList{QStringLiteral("문서 #%20.md")});

        // 멈춘 드라이브 하나가 다른 드라이브를 막지 않는다.
        QFile Slow(Config + "/tree.slow");
        CHECK(Slow.open(QIODevice::WriteOnly));
        Slow.close();
        CHECK(T.Expand("C:"));
        T.tree_->expand(T.At("C:/slow"));
        QElapsedTimer Clock;
        Clock.start();
        CHECK(T.Expand(QStringLiteral("D:/많은 파일")));
        qInfo() << "1,201 items ms" << Clock.elapsed();
        CHECK(T.Rows(QStringLiteral("D:/많은 파일")).size() == 1201 && T.Rows("C:/slow") == QStringList{"읽는 중…"});
        CHECK(T.Rows(QStringLiteral("D:/많은 파일")).at(11) == QStringLiteral("파일 10.md"));
        // 읽는 중에 접으면 그 요청은 끝나고 늦은 답은 버린다.
        T.tree_->collapse(T.At("C:/slow"));
        CHECK(Slow.remove());
        QTest::qWait(300);
        CHECK(T.Rows("C:/slow").isEmpty());
        CHECK(T.Expand("C:/slow") && T.Rows("C:/slow") == QStringList{"a.md"});

        // 감시는 펼친 폴더만 한다.
        const auto Many = T.Plain(QStringLiteral("D:/많은 파일"));
        CHECK(PeerTree::Wait([&] { return T.Count("fs.watch\t" + Many, true) == 1; }));
        const auto Lists = T.Count("fs.list\t" + Many, true);
        CHECK(QFile(Drives + QStringLiteral("/D/많은 파일/파일 0.md")).rename(Drives + QStringLiteral("/D/많은 파일/바뀐 이름.md")));
        CHECK(PeerTree::Wait([&] { return T.Has(QStringLiteral("D:/많은 파일"), QStringLiteral("바뀐 이름.md")) && !T.Has(QStringLiteral("D:/많은 파일"), QStringLiteral("파일 0.md")); }));
        CHECK(T.Count("fs.list\t" + Many, true) == Lists);
        CHECK(T.Count("fs.watch\t" + T.Plain(QStringLiteral("D:/백업"))) == 0);
        T.tree_->collapse(T.At(QStringLiteral("D:/많은 파일")));
        CHECK(PeerTree::Wait([&] { return T.Count("unwatch\t" + Many, true) == 1; }));

        // 문서를 열면 그 폴더까지 펼쳐 고른다. 위쪽 작업 공간은 한 번만 묻는다.
        CHECK(!Window.Handle({{"action", "open"}, {"path", T.Uri(File)}}).contains("error"));
        CHECK(PeerTree::Wait([&] { return State(1)["lifecycle"] == "ready"; }, 15000) || (qWarning() << State(1), false));
        CHECK(PeerTree::Wait([&] { return T.tree_->currentIndex().isValid() && T.tree_->currentIndex() == T.At(File); }));
        CHECK(Window.windowTitle() == QStringLiteral("변경 이력.md — 작업실 PC D:\\프로젝트\\납품 — HyperEditor"));
        // 초점이 트리에 있어도 고른 줄의 글자가 바탕과 구분된다.
        const auto Dark = [&] {
            const auto Row = T.tree_->viewport()->grab(T.tree_->visualRect(T.At(File))).toImage();
            int Count = 0;
            for (int Y = 4; Y < Row.height() - 4; ++Y) for (int X = 26; X < Row.width() - 6; ++X) Count += qGray(Row.pixel(X, Y)) < 90;
            return Count;
        };
        T.tree_->scrollTo(T.At(File));
        const int Plain = Dark();
        Window.activateWindow();
        T.tree_->setFocus();
        CHECK(PeerTree::Wait([&] { return T.tree_->hasFocus() && T.tree_->isActiveWindow(); }));
        CHECK((Plain > 40 && Dark() > 40) || (qWarning() << "dark pixels" << Plain << Dark(), false));
        CHECK(T.panel_->findChild<QLabel *>("explorerPath")->toolTip().contains(QStringLiteral("작업실 PC D:\\프로젝트\\납품")));
        auto *Where = Window.findChild<QLabel *>("status.serverPath");
        CHECK(Where && Where->toolTip().endsWith(QStringLiteral("작업실 PC D:\\프로젝트\\납품\\변경 이력.md")));
        auto *Chip = Window.findChild<QPushButton *>("documentRemoteServer");
        CHECK(Chip && Chip->text().contains(QStringLiteral("작업실 PC에 저장")));

        // 앞서 이 PC 의 문서를 봤어도 그 드라이브는 남지 않는다.
        CHECK(T.Drives() == 0);
        auto All = T.panel_->CurrentSettings();
        All.showAllDrives_ = true; T.panel_->ApplySettings(All);
        CHECK(PeerTree::Wait([&] { return T.Drives() > 0; }) && T.Top().size() == 2);
        All.showAllDrives_ = false; T.panel_->ApplySettings(All);
        CHECK(T.Drives() == 0);

        // 필터: 찾을 말을 보내고 맞는 경로만 받는다.
        auto *Filter = T.panel_->findChild<QLineEdit *>("explorerFilter");
        T.panel_->SetDocumentFolder(T.Uri(QStringLiteral("D:/많은 파일")));
        const auto Before = T.Log().size();
        Filter->setText(QStringLiteral("견적"));
        CHECK(PeerTree::Wait([&] { return T.At(QStringLiteral("D:/많은 파일/하위/바늘 견적.md")).isValid(); }));
        CHECK(PeerTree::Wait([&] { return T.panel_->findChild<QLabel *>("explorerFooter")->text() == QStringLiteral("1개 찾음"); }));
        auto Asked = T.Log().mid(Before);
        CHECK(Asked.filter("fs.find").size() == 1 && Asked.filter("fs.list").isEmpty());
        Filter->setText("*.md");
        CHECK(PeerTree::Wait([&] { return T.panel_->findChild<QLabel *>("explorerFooter")->text().contains(QStringLiteral("1000개만")); }) || (qWarning() << T.panel_->findChild<QLabel *>("explorerFooter")->text(), false));
        Filter->clear();
        CHECK(PeerTree::Wait([&] { return !T.At(QStringLiteral("D:/많은 파일/하위/바늘 견적.md")).isValid(); }));
        T.panel_->SetDocumentFolder(T.Uri(Work));

        // '이 폴더에서 찾기': B 가 찾고 맞는 줄만 받는다.
        CHECK(T.Menu(Work, QStringLiteral("이 폴더에서 찾기…")).size() > 5);
        auto *Search = Window.findChild<search::Panel *>("documentSearchPanel");
        CHECK(Search);
        Search->SetQuery("TODO");
        CHECK(PeerTree::Wait([&] { return Search->Summary().contains(QStringLiteral("1건")); }));
        CHECK(Search->findChild<QLineEdit *>("documentSearchRoot")->text() == QStringLiteral("작업실 PC D:\\프로젝트\\납품"));
        CHECK(T.Count("fs.find\t" + T.Plain(Work) + "\ttext\tTODO", true) == 1);

        // 파일 조작. 이름을 정하기 전에는 B 에 아무것도 만들지 않는다.
        const auto Real = Drives + QStringLiteral("/D/프로젝트/납품/");
        CHECK(T.Menu(Work) == QStringList({"새 파일…", "새 폴더…", "-", "이 폴더에서 찾기…", "워크스페이스로 열기", "-", "이름 바꾸기\tF2",
            QStringLiteral("작업실 PC의 휴지통으로 삭제\tDel"), "-", "경로 복사\tCtrl+Shift+C", "상대 경로 복사", "HyperCommander에서 보기"})
            || (qWarning() << T.Menu(Work), false));
        T.Menu(Work, QStringLiteral("새 폴더…"));
        QTest::qWait(200);
        CHECK(!QFileInfo::exists(Real + QStringLiteral("새 폴더")) && T.Type(QStringLiteral("검수 #1")));
        CHECK(PeerTree::Wait([&] { return QFileInfo(Real + QStringLiteral("검수 #1")).isDir() && T.At(Work + QStringLiteral("/검수 #1")).isValid(); }));
        T.Menu(Work + QStringLiteral("/검수 #1"), QStringLiteral("새 파일…"));
        CHECK(T.Type(QStringLiteral("결과 100%.md")));
        CHECK(PeerTree::Wait([&] { return QFileInfo(Real + QStringLiteral("검수 #1/결과 100%.md")).isFile(); }));
        CHECK(PeerTree::Wait([&] { return T.At(Work + QStringLiteral("/검수 #1/결과 100%.md")).isValid(); }));
        T.Menu(Work + QStringLiteral("/검수 #1"), QStringLiteral("이름 바꾸기"));
        CHECK(T.Type(QStringLiteral("검수 끝")));
        CHECK(PeerTree::Wait([&] { return T.At(Work + QStringLiteral("/검수 끝")).isValid() && !T.At(Work + QStringLiteral("/검수 #1")).isValid(); }));
        CHECK(QFileInfo(Real + QStringLiteral("검수 끝/결과 100%.md")).isFile());
        T.Menu(Work + QStringLiteral("/검수 끝"), QStringLiteral("작업실 PC의 휴지통으로 삭제"));
        CHECK(PeerTree::Wait([&] { return !T.At(Work + QStringLiteral("/검수 끝")).isValid(); }, 20000));
        const auto Bin = Recycled(Real + QStringLiteral("검수 끝"));
        CHECK(!QFileInfo::exists(Real + QStringLiteral("검수 끝")) && Bin.size() == 1);
        Forget(Bin.first());
        // 드라이브와 허용한 폴더 자신은 바꾸거나 지우지 못한다.
        bool Enabled = true;
        T.Menu("D:", QStringLiteral("작업실 PC의 휴지통으로 삭제"), &Enabled);
        CHECK(!Enabled);

        // 연결이 끊긴 동안 예전 내용을 흐리게 두고, 다시 붙으면 펼친 폴더를 한 번씩 읽는다.
        auto *Band = T.panel_->findChild<fm::ui::StatusBand *>("explorerRemoteBand");
        CHECK(Band && !Band->isVisible());
        const auto Rows = T.Rows(Work);
        CHECK(T.Send("down"));
        CHECK(PeerTree::Wait([&] { return Band->isVisible(); }, 15000));
        CHECK(T.remote_->IsStale(T.remote_->Find(T.Uri(File))) && T.Rows(Work) == Rows);
        CHECK(QFile::remove(Real + QStringLiteral("견적서.xlsx")));
        const auto Lost = T.Count("fs.list\t" + T.Plain(Work), true);
        CHECK(T.Send("up"));
        CHECK(PeerTree::Wait([&] { return !Band->isVisible() && !T.Has(Work, QStringLiteral("견적서.xlsx")); }, 30000));
        QTest::qWait(600);
        CHECK(T.Count("fs.list\t" + T.Plain(Work), true) == Lost + 1 && T.At(File).isValid());

        // 상위 작업 공간은 요청 한 번으로 찾아 묶는다.
        const auto Note = QStringLiteral("D:/작업/안/깊은 곳/노트.md");
        CHECK(!Window.Handle({{"action", "open"}, {"path", T.Uri(Note)}, {"ancestors", "plain"}}).contains("error"));
        CHECK(PeerTree::Wait([&] { return Window.WorkspaceRoot() == T.Uri(QStringLiteral("D:/작업")); }, 15000));
        CHECK(T.Count("fs.find\t" + T.Plain(QStringLiteral("D:/작업/안/깊은 곳")) + "\tabove") == 1);
        CHECK(PeerTree::Wait([&] { return T.panel_->CurrentMode() == ExplorerPanel::Mode::Workspace && T.Top() == QStringList{QStringLiteral("안")}; }));
        CHECK(T.Drives() == 0 && PeerTree::Wait([&] { return T.At(Note).isValid() && T.tree_->currentIndex() == T.At(Note); }));
        CHECK(Window.CloseWorkspace());

        CHECK(T.Expand("D:") && T.Expand(QStringLiteral("D:/프로젝트")) && T.Expand(Work));
        if (const int Failed = peerViewerTree(T, Source.fileName(), Work, File, Local + "/viewer")) return Failed;

        // 보기만 허용하면 바꾸는 메뉴가 흐려진다.
        CHECK(T.Send("view"));
        T.remote_->Reload(T.root_);
        CHECK(PeerTree::Wait([&] { return !T.remote_->Writable(T.root_); }, 20000));
        CHECK(T.Expand("D:") && T.Expand(QStringLiteral("D:/프로젝트")) && PeerTree::Wait([&] { return T.At(Work).isValid(); }));
        T.Menu(Work, QStringLiteral("새 파일…"), &Enabled);
        CHECK(!Enabled);

        // 꺼진 PC 를 펼치면 그 아래에 이유와 [다시 연결]이 나온다.
        QModelIndex Off;
        for (int Row = 0; Row < T.remote_->rowCount(); ++Row) if (T.remote_->index(Row, 0).data() == QStringLiteral("노트북")) Off = T.remote_->index(Row, 0);
        CHECK(Off.isValid());
        T.tree_->expand(T.view_->FromRemote(Off));
        CHECK(PeerTree::Wait([&] { return T.remote_->LinkOf(T.remote_->Uri(Off)) == RemoteLink::Failed; }, 40000));
        auto *Again = T.panel_->findChild<QAbstractButton *>("explorerRemoteRetry");
        CHECK(Again && Again->text() == QStringLiteral("다시 연결") && !T.panel_->findChild<QLabel *>("explorerRemoteReason")->text().isEmpty());
        CHECK(!Band->isVisible());
        return 0;
    }

    // 시안 PeerTree 와 PeerTreeStates 를 같은 크기로 찍는다. 글자는 모두 제품이 만든 것이고 자료만 시안의 예와 같다.
    inline int peerTreeShots(PeerTree &T, const QString &Shots, const QString &Local)
    {
        using namespace document;
        using explorer::RemoteLink;
        const auto Work = QStringLiteral("D:/프로젝트/납품"), File = Work + QStringLiteral("/변경 이력.md");
        const auto Near = qEnvironmentVariable("HC_T1_LOCAL", Local) + QStringLiteral("/설계 문서");
        CHECK(QDir().mkpath(Near + QStringLiteral("/이미지")));
        for (const auto *Name : {"main.cpp", "config.json", "README.rst"}) {
            QFile Source(Near + '/' + Name);
            CHECK(Source.open(QIODevice::WriteOnly) && Source.write("// sample\r\n") > 0);
        }
        for (const auto *Key : {"markdown/editorMode", "markdown/viewerMode"}) AppSettings().setValue(Key, "source");
        // 이 PC 의 다른 폴더 이름은 찍지 않는다. 로컬 줄이 보이는 그림만 탐색기의 '제외 폴더' 설정으로 감춘다.
        QStringList Others;
        for (QDir Above(Near); Above.cdUp();) {
            for (const auto &Name : Above.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
                if (!(Near + '/').startsWith(Above.filePath(Name) + '/', Qt::CaseInsensitive)) Others << Name;
            if (Above.isRoot()) break;
        }
        DocumentWorkspaceWidget Window(Local + "/recovery", false);
        Window.resize(1440, 900);
        Window.show();
        Window.resize(1440, 900);
        T.Bind(Window);
        Window.activateWindow();
        const auto Usual = T.panel_->CurrentSettings();
        const auto Conceal = [&](bool On) {
            auto Now = Usual;
            if (On) Now.excluded_ << Others;
            T.panel_->ApplySettings(Now);
            QTest::qWait(200);
        };

        auto *Docks = Window.findChild<fm::dock::DockManager *>("documentDocks");
        auto *Tool = Docks ? Docks->findDockWidget("tool:explorer") : nullptr;
        CHECK(Tool && Tool->dockArea());
        const auto State = [&](int At) { return Window.Snapshot()["documents"].toArray().at(At).toObject(); };
        const auto Open = [&](const QString &Path, int At) {
            return !Window.Handle({{"action", "open"}, {"path", Path}}).contains("error") && PeerTree::Wait([&] { return State(At)["lifecycle"] == "ready"; }, 15000);
        };
        const auto Quiet = [&] {
            const bool Done = PeerTree::Wait([&] { auto *Overlay = Window.findChild<QWidget *>("documentProgressOverlay"); return !Overlay || !Overlay->isVisible(); });
            QTest::qWait(400);
            return Done;
        };
        const auto Cell = [&] {
            Docks->setAreaSize(Tool->dockArea(), Qt::Horizontal, 306);
            QTest::qWait(100);
            Window.resize(1440, Window.height() - (T.panel_->height() - 480));
            QTest::qWait(300);
            return T.panel_->size() == QSize(304, 480) || (qWarning() << "panel" << T.panel_->size(), false);
        };
        const auto Grab = [](QWidget &From, QWidget *Panel) {
            // 활성 창의 선택 색으로 찍는다.
            From.activateWindow();
            (void)QTest::qWaitForWindowActive(&From, 1000);
            return From.grab(QRect(Panel->mapTo(&From, QPoint()), Panel->size())); };
        // 트리를 눌러 고른 모습으로 찍는다.
        const auto Panel = [&] { T.tree_->setFocus(); return Grab(Window, T.panel_); };
        QPixmap Cells[8], Popup;

        CHECK(Open(Near + "/main.cpp", 0) && Open(T.Uri(File), 1));
        CHECK(PeerTree::Wait([&] { return T.tree_->currentIndex() == T.At(File) && T.Loaded(Work); }));
        // 시안에는 개요 창이 없다.
        if (auto *Outline = Docks->findDockWidget("tool:outline")) Outline->toggleView(false);
        Docks->setAreaSize(Tool->dockArea(), Qt::Horizontal, 304);
        for (auto *View : Window.findChildren<QTextView *>()) {
            if (!View->isVisible()) continue;
            auto *Text = static_cast<ScintillaQtDirectBackend *>(View->Backend());
            Text->Send(SCI_GOTOPOS, Text->Send(SCI_POSITIONFROMLINE, 4) + 2);
        }
        T.tree_->expand(T.view_->GroupIndex());
        CHECK(Quiet());
        Window.activateWindow();
        CHECK(QTest::qWaitForWindowActive(&Window));
        CHECK(Window.grab().save(Shots.arg("PeerTree")));
        qInfo() << "title" << Window.windowTitle();

        // 열린 폴더가 없을 때
        CHECK(Cell());
        for (int At = 0; At < 2; ++At) CHECK(!Window.Handle({{"action", "close"}, {"documentId", State(0)["documentId"]}}).contains("error"));
        CHECK(PeerTree::Wait([&] { return T.panel_->CurrentMode() == ExplorerPanel::Mode::Empty; }));
        QTest::qWait(400);
        Cells[7] = Panel();

        // 내 PC 의 문서, 더 보기 메뉴, 연결되지 않은 PC
        CHECK(Open(Near + "/main.cpp", 0) && Quiet());
        Conceal(true);
        T.tree_->scrollToTop();
        Cells[0] = Panel();
        QPoint Where;
        QTimer::singleShot(0, T.tree_, [&] {
            auto *Menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!Menu) return;
            for (auto *Each : Menu->actions()) if (Each->text() == QStringLiteral("다른 PC 표시")) Menu->setActiveAction(Each);
            Popup = Menu->grab();
            Where = Menu->pos() - T.panel_->mapToGlobal(QPoint());
            Menu->close();
        });
        T.panel_->findChild<QAbstractButton *>("explorerMore")->click();
        CHECK(!Popup.isNull());
        Cells[4] = Cells[0];
        { QPainter P(&Cells[4]); P.drawPixmap(QPoint(qMin(Where.x(), 304 - int(Popup.deviceIndependentSize().width())), Where.y()), Popup); }

        // 다른 PC 의 폴더 메뉴, 끊긴 동안, 작업 공간, 보기 전용
        Conceal(false);
        CHECK(Open(T.Uri(File), 1) && PeerTree::Wait([&] { return T.tree_->currentIndex() == T.At(File); }) && Quiet());
        CHECK(T.Menu(Work, QStringLiteral("워크스페이스로 열기"), nullptr, &Cells[5]).size() > 5 && !Cells[5].isNull());
        T.tree_->setCurrentIndex(T.At(File));
        T.tree_->scrollToTop();
        CHECK(T.Send("down"));
        CHECK(PeerTree::Wait([&] { return T.panel_->findChild<QWidget *>("explorerRemoteBand")->isVisible(); }, 15000));
        QTest::qWait(300);
        Cells[3] = Panel();
        CHECK(T.Send("up"));
        CHECK(PeerTree::Wait([&] { return !T.panel_->findChild<QWidget *>("explorerRemoteBand")->isVisible(); }, 30000));
        CHECK(Window.OpenWorkspace(T.Uri(Work)));
        CHECK(PeerTree::Wait([&] { return T.panel_->CurrentMode() == ExplorerPanel::Mode::Workspace && T.Top().size() == 7; }));
        // 앞서 찍은 배율이 남긴 '지난 세션' 알림은 시안에 없다.
        T.panel_->HideNotice();
        QTest::qWait(400);
        CHECK(T.tree_->y() < 100);
        Cells[1] = Panel();
        CHECK(Window.CloseWorkspace());
        CHECK(!Window.Handle({{"action", "open"}, {"path", Near + "/main.cpp"}}).contains("error"));
        CHECK(PeerTree::Wait([&] { return T.Drives() == 1; }));
        Conceal(true);
        T.tree_->collapseAll();
        QModelIndex Off;
        for (int Row = 0; Row < T.remote_->rowCount(); ++Row) if (T.remote_->index(Row, 0).data() == QStringLiteral("노트북")) Off = T.remote_->index(Row, 0);
        T.tree_->setCurrentIndex(T.view_->FromRemote(Off));
        T.tree_->expand(T.view_->FromRemote(Off));
        CHECK(PeerTree::Wait([&] { return T.remote_->LinkOf(T.remote_->Uri(Off)) == RemoteLink::Failed; }, 40000));
        QTest::qWait(400);
        T.tree_->scrollToTop();
        Cells[6] = Panel();
        if (const int Failed = peerViewerTree(T, Near + "/main.cpp", Work, File, Local + "/viewer", &Cells[2])) return Failed;

        auto Map = hc::tests::Board(Window, QStringLiteral("탐색기의 상태별 모습"),
            QStringLiteral("HyperViewer와 HyperEditor가 같은 탐색기를 씁니다. 다른 PC는 드라이브와 나란히 트리의 맨 위 단계에 나타납니다."), 1232);
        {
            QPainter P(&Map);
            const auto Colors = fm::style::themeColorsFor(&Window);
            auto Head = QApplication::font(); Head.setWeight(QFont::DemiBold);
            const char *Heads[] = {"내 PC의 문서를 보는 동안", "작업실 PC의 폴더를 워크스페이스로", "HyperViewer (보기 전용)", "연결이 끊긴 동안",
                "더 보기 메뉴", "작업실 PC의 폴더에서 연 메뉴", "연결되지 않은 PC를 펼칠 때", "열린 폴더가 없을 때"};
            // 메뉴는 칸보다 넓을 수 있어 마지막에 그린다.
            for (const int At : {0, 1, 2, 3, 6, 7, 4, 5}) {
                const QPoint Corner(64 + At % 4 * 336, At < 4 ? 161 : 703);
                P.setFont(Head); P.setPen(Colors[fm::style::Token::Fg]);
                P.drawText(Corner + QPoint(0, -14), QString::fromUtf8(Heads[At]));
                P.fillRect(QRect(Corner, QSize(304, 480)), Colors[fm::style::Token::Surface]);
                P.setPen(Colors[fm::style::Token::Line]); P.drawRect(QRect(Corner, QSize(303, 479)));
                if (At == 5) P.drawPixmap(Corner.x() + 152 - int(Cells[At].deviceIndependentSize().width() / 2), Corner.y(), Cells[At]);
                else P.drawPixmap(QRect(Corner + QPoint(1, 1), QSize(302, 478)), Cells[At], QRectF(QPointF(1, 1) * Cells[At].devicePixelRatio(), QSizeF(302, 478) * Cells[At].devicePixelRatio()));
            }
        }
        CHECK(Map.save(Shots.arg("PeerTreeStates")));
        return 0;
    }

    // 다른 PC 에 있는 Sphinx 프로젝트를 탐색기에서 빌드한다. 빌드 도구는 그 PC 의 시험 프로그램이고, 이쪽에는 Python 이 없다.
    inline int peerBuildChecks(const QString &Config, const QString &Id, const QString &Folder, const QString &Local)
    {
        using namespace document;
        PeerTree T;
        T.config_ = Config; T.root_ = "hc://" + Id + "/" + Folder;
        const auto Project = QStringLiteral("작업/문서 폴더");
        const bool Allowed = !QCoreApplication::arguments().contains("refused");
        DocumentWorkspaceWidget Window(Local + "/recovery", false);
        Window.resize(1440, 900);
        Window.show();
        T.Bind(Window);
        CHECK(Window.OpenWorkspace(T.Uri(QStringLiteral("작업"))));
        CHECK(PeerTree::Wait([&] { return T.panel_->CurrentMode() == ExplorerPanel::Mode::Workspace && T.At(Project).isValid(); }));
        const auto Build = QStringLiteral("빌드…");
        const auto Offered = [&](const QString &Path) { return T.Menu(Path).contains(Build); };
        if (!Allowed) {
            // 터미널과 명령 실행을 허용하지 않은 PC 에는 빌드가 없다.
            QTest::qWait(1500);
            CHECK(!Offered(Project));
            return 0;
        }
        CHECK(PeerTree::Wait([&] { return Offered(Project); }));
        CHECK(!Offered(QStringLiteral("작업/다른 폴더")));
        CHECK(!Window.findChild<QPlainTextEdit *>("rstLog"));

        // 빌더를 고르고 빌드한다. 끝난 뒤 HyperCommander 를 띄우지는 않는다.
        QStringList Asked;
        QString Builder = "text", Where;
        QTimer Dialogs;
        QObject::connect(&Dialogs, &QTimer::timeout, &Window, [&] {
            auto *Open = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!Open || !Open->isVisible()) return;
            if (Open->objectName() != "sphinxBuildDialog") {
                for (const auto *Text : Open->findChildren<QLabel *>()) Asked << Text->text();
                Open->reject();
                return;
            }
            Open->findChild<QComboBox *>("sphinxBuild.builder")->setCurrentText(Builder);
            for (auto *Box : Open->findChildren<QCheckBox *>()) Box->setChecked(false);
            Where = Open->findChild<QLineEdit *>("sphinxBuild.output")->text();
            Open->findChild<QPushButton *>("sphinxBuild.build")->click();
        });
        Dialogs.start(30);
        T.Menu(Project, Build);
        const auto Log = [&] { auto *Text = Window.findChild<QPlainTextEdit *>("rstLog"); return Text ? Text->toPlainText() : QString(); };
        if (!PeerTree::Wait([&] { return Log().contains(QStringLiteral("빌드 완료: 작업실 PC ")); }, 20000)) {
            qWarning().noquote() << Log() << Asked << Window.Snapshot()["documents"];
            return 1;
        }
        const auto Native = QDir::toNativeSeparators(Folder + '/' + Project);
        CHECK(Where.startsWith(Native + '\\'));
        CHECK((Log().contains("args|-X|utf8|-m|sphinx|-b|text|" + Folder + '/' + Project + '|') && Log().contains("folder|" + Native)) || (qWarning().noquote() << Log(), false));
        CHECK(Window.windowTitle().startsWith("index.rst") && Asked.isEmpty());

        // 실패하면 종료 코드를 알린다. 이미 열린 문서로 다시 빌드한다.
        Builder = "man";
        const int Documents = int(Window.Snapshot()["documents"].toArray().size());
        T.Menu(Project, Build);
        CHECK(PeerTree::Wait([&] { return Log().contains(QStringLiteral("종료 코드 3")) && !Asked.isEmpty(); }, 20000));
        CHECK(Log().contains("error on the other channel") && Window.Snapshot()["documents"].toArray().size() == Documents);
        return 0;
    }

    inline int peerTreeChecks(const QString &Config, const QString &Id, const QString &Drives, const QString &Local)
    {
        PeerTree T;
        T.config_ = Config; T.root_ = "hc://" + Id + "/";
        const auto Shots = qEnvironmentVariable("HC_T1_SHOTS");
        const int Failed = Shots.isEmpty() ? peerTreeSteps(T, Config, Drives, Local) : peerTreeShots(T, Shots, Local);
        // 어디까지 물었는지 보면 실패한 까닭을 알 수 있다.
        if (Failed) qWarning().noquote() << "requests seen by B:\n" + T.Log().mid(qMax(0, T.Log().size() - 40)).join('\n');
        return Failed;
    }
}
