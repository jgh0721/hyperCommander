#include "stdafx.h"

/// UIs
#include "HyperCommander/UIs/bookService.hpp"
#include "HyperCommander/UIs/cmpPanelBooks.hpp"
#include "HyperCommander/UIs/cmpPanel.hpp"
#include "HyperCommander/UIs/Components/documentPage.hpp"
#include "HyperCommander/UIs/dlgMain.hpp"
#include "HyperCommander/UIs/panelSet.hpp"
#include "HyperCommander/UIs/previewFullscreen.hpp"
#include "HyperCommander/UIs/soloMode.hpp"
#include "UniqueLibs/workspace/ui/workspaceBar.hpp"
#include "HyperCommander/UIs/workspaceManager.hpp"
#include "HyperCommander/UIs/workspacePage.hpp"
#include "HyperCommander/UIs/workspaceUi.hpp"

/// 기타 헤더파일
#include "tests/nativeTestInput.hpp"

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/qtPluginViewerSurface.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QEventLoop>
#include <QtTest>
#include <QAbstractButton>
#include <QLabel>
#include <QListWidget>
#include <QLineEdit>
#include <QMenu>
#include <QScreen>
#include <QTemporaryDir>
#include <fmstyle/ThemeManager.h>
#include <thread>

#ifndef Q_MOC_RUN
#include "samples.hpp"
#include "nativeInput.hpp"
#endif

namespace hc::tests::desktop
{
    using namespace hc::books;
    namespace B = hc::books::ui;
    using Document = hc::document::DocumentTab;
    using Theme = fm::style::ThemeManager;

    class BookDesktop final : public QObject
    {
        Q_OBJECT
        QString root_ = qEnvironmentVariable("HC_BOOK_DESKTOP_ROOT");
        QString books_ = root_ + "/books";
        bool smoke_ = qEnvironmentVariable("HC_BOOK_SMOKE") == "1";
        bool second_ = qEnvironmentVariable("HC_BOOK_PHASE") == "2";
        QPointer<QMainUI> main_;
        QPointer<CmpPanel> left_, right_;
        QPointer<B::ShelfPage> shelf_;
        BookService* service_ = nullptr;
        QString test_;
        bool closing_ = false;
        QElapsedTimer start_;
        QElapsedTimer clock_;
        const bool trace_ = qEnvironmentVariable("HC_BOOK_TRACE") == "1";
        QTimer pulse_;
        qint64 tick_ = 0, maxDelay_ = 0, stalls_ = 0;
        QSet<QString> covers_;
        qint64 painted_ = -1;

        bool eventFilter(QObject* Watched, QEvent* Event) override
        {
            // 네이티브 입력이 어느 위젯에 닿았고 그 사이 초점이 어디로 갔는지 남긴다.
            if (trace_ && Watched->isWidgetType()) {
                static const QHash<int, const char*> Names = {
                    {QEvent::MouseButtonPress, "press"}, {QEvent::MouseButtonRelease, "release"}, {QEvent::MouseButtonDblClick, "double"},
                    {QEvent::FocusIn, "focusIn"}, {QEvent::FocusOut, "focusOut"}, {QEvent::WindowActivate, "activate"},
                    {QEvent::WindowDeactivate, "deactivate"}, {QEvent::Show, "show"}, {QEvent::Hide, "hide"}, {QEvent::KeyPress, "keyPress"},
                    {QEvent::ShortcutOverride, "override"}, {QEvent::Shortcut, "shortcut"}};
                auto* W = static_cast<QWidget*>(Watched);
                const auto Type = Event->type();
                const bool Visible = Type == QEvent::Show || Type == QEvent::Hide;
                if (Names.contains(Type) && (!Visible || W->isWindow()) && (Type != QEvent::WindowActivate || W->isWindow())
                    && (Type != QEvent::WindowDeactivate || W->isWindow())) {
                    const auto Reason = Type == QEvent::FocusIn || Type == QEvent::FocusOut ? int(static_cast<QFocusEvent*>(Event)->reason()) : -1;
                    auto* B = qobject_cast<QAbstractButton*>(W);
                    const bool Keys = Type == QEvent::KeyPress || Type == QEvent::ShortcutOverride;
                    if (Keys && W != QApplication::focusWidget()) return false;
                    if (Keys) qInfo() << "key" << Names[Type] << static_cast<QKeyEvent*>(Event)->keyCombination() << W->objectName();
                    else if (Type == QEvent::Shortcut) qInfo() << "key shortcut" << static_cast<QShortcutEvent*>(Event)->key() << W->objectName();
                    else qInfo().noquote() << "ev" << clock_.elapsed() << Names[Type] << W->metaObject()->className() << W->objectName()
                        << (B ? B->accessibleName().left(24) + "|" + B->text().left(16) : QString()) << Reason << (B && B->isDown() ? "down" : "");
                }
            }
            if (painted_ < 0 && Event->type() == QEvent::Paint) {
                auto* Tile = qobject_cast<QAbstractButton*>(Watched);
                if (Tile && Tile->accessibleName().startsWith("검사") && Tile->isVisible())
                    painted_ = start_.elapsed();
            }
            return false;
        }

        const Listing& catalog() const { return service_->Catalog(); }
        HWND shell() const { return windowOf(main_); }
        bool press(std::initializer_list<WORD> Keys) const { return key(shell(), Keys); }
        auto* grid() const { return shelf_->findChild<QWidget*>("bookGrid"); }

        Work work(const QString& Title) const
        {
            for (const auto& Item : catalog().works_)
                if (Item.metadata_.title_ == Title || Item.metadata_.series_ == Title) return Item;
            return {};
        }

        Volume part(const QString& Title, int Number = 1) const
        {
            const auto W = work(Title);
            return W.volumes_.value(Number - 1);
        }

        Volume byId(const QString& Id) const
        {
            for (const auto& W : catalog().works_)
                for (const auto& V : W.volumes_) if (V.id_ == Id) return V;
            return {};
        }

        QAbstractButton* tile(const QString& Name) const
        {
            if (auto* Grid = grid()) for (auto* Item : Grid->findChildren<QAbstractButton*>())
                if (Item->isVisible() && Item->accessibleName().startsWith(Name + ",")
                    && Grid->rect().contains(Item->geometry().center())) return Item;
            return nullptr;
        }

        bool select(const QString& Title, int Clicks = 1)
        {
            if (!QTest::qWaitFor([&] { return tile(Title) != nullptr; }, 3500)) {
                qWarning() << "Missing visible tile" << Title << catalog().volumeCount_;
                return false;
            }
            if (!click(tile(Title), Clicks)) return false;
            return QTest::qWaitFor([&] {
                return !work(Title).id_.isEmpty() && shelf_->Capture().selection_.workId_ == work(Title).id_;
            }, 2000);
        }

        Document* doc() const
        {
            auto* Page = right_ ? right_->Document() : nullptr;
            return Page ? Page->Document() : nullptr;
        }

        QJsonObject view() const
        {
            if (!doc()) return {};
            const auto Documents = doc()->Details().documentState_["documents"].toArray();
            return Documents.isEmpty() ? QJsonObject{} : Documents.first().toObject()["view"].toObject();
        }

        QJsonObject book() const { return view()["book"].toObject(); }
        QJsonObject pos() const { return book()["position"].toObject(); }
        int page() const { return pos()["page"].toInt(-1); }
        QString activeId() const { return book()["volumeId"].toString(); }
        QString tabId() const { return right_->DescribeTab(right_->CurrentTabIndex()).id_; }

        bool ready(const QString& Id, bool Private = false)
        {
            const bool Ok = !Id.isEmpty() && QTest::qWaitFor([&] {
                if (!doc() || !doc()->Running()) return false;
                const auto Details = doc()->Details();
                const auto Host = Details.host_.processId_;
                if (!Host || Host == GetCurrentProcessId() || !Details.documentChannel_ || !IsWindow(
                    reinterpret_cast<HWND>(quintptr(Details.window_.toULongLong(nullptr, 16))))) return false;
                return activeId() == Id && (Private ? book()["privateReading"].toBool() && !book().contains("position")
                        && view()["reading"].toObject()["pageCount"].toInt() > 0 : book()["ready"].toBool() && !pos().isEmpty());
            }, 10000);
            if (!Ok) qWarning() << "Viewer not ready" << Id << book() << (doc() ? doc()->Error() : "missing document")
                                << (doc() ? doc()->StatusLeft() : "");
            return Ok;
        }

        bool focus(bool Reader)
        {
            const auto Ok = QTest::qWaitFor([&] {
                if (!front(shell()) || !focused()) return false;
                if (Reader) return doc() && doc()->HasInputFocus() && CPanelSet::Of(main_)->Active() == right_;
                auto* Current = QApplication::focusWidget();
                return Current && (Current == shelf_ || shelf_->isAncestorOf(Current)) && NativeFocusReaches(Current)
                    && CPanelSet::Of(main_)->Active() == left_;
            }, 2500);
            traceFocus(Reader ? "reader" : "shelf");
            return Ok;
        }

        bool closeBook()
        {
            const int Count = right_->TabCount();
            return doc() && press({VK_CONTROL, 'W'}) && QTest::qWaitFor([&] { return right_->TabCount() == Count - 1; }, 5000);
        }

        bool change(Change Value)
        {
            const auto Id = service_->Write(std::move(Value));
            if (!Id) return false;
            QSignalSpy Finished(service_->Store(), &Library::finished);
            bool Ok = false;
            return QTest::qWaitFor([&] {
                for (const auto& Row : Finished)
                    if (Row.first().toULongLong() == Id) {
                        Ok = Row.last().toString().isEmpty();
                        if (!Ok) qWarning() << Row.last();
                        return true;
                    }
                return false;
            }, 4000) && Ok;
        }

        // 새 질의를 DB 작업 큐로 보내 보이는 탭의 임시 위치와 따로 확인한다.
        Volume stored(const QString& Id, int* Rating = nullptr)
        {
            Volume Result;
            auto* Store = service_->Store();
            const auto Request = Store->Submit(FindVolume{Id, {}});
            QObject Listener;
            connect(Store, &Library::found, &Listener, [&](RequestId Number, const Work& Item) {
                if (Number != Request) return;
                if (Rating) *Rating = Item.rating_;
                for (const auto& V : Item.volumes_) if (V.id_ == Id) Result = V;
            });
            if (!QTest::qWaitFor([&] { return !Result.id_.isEmpty(); }, 2000)) qWarning() << "DB lookup failed" << Id;
            return Result;
        }

        bool configure()
        {
            auto Value = service_->Current();
            Value.folders_ = {Folder{books_, {Kind::Comic, Kind::Webtoon, Kind::Epub, Kind::Pdf}}};
            QString Error;
            if (!service_->Save(Value, Error)) { qWarning() << Error; return false; }
            return true;
        }

        void sampleDelay()
        {
            const auto Now = start_.elapsed();
            if (Now - tick_ > 50) { ++stalls_; qInfo() << "gap at" << tick_ << "ms for" << Now - tick_; }
            maxDelay_ = qMax(maxDelay_, Now - tick_);
            tick_ = Now;
        }

    private slots:
        void init()
        {
            test_ = QTest::currentTestFunction();
            clock_.start();
            if (trace_) qApp->installEventFilter(this);
            QVERIFY(smoke_ ? test_ == "firstRun" : nativeEnabled());
            QVERIFY(QStandardPaths::isTestModeEnabled());
            QCOMPARE(QGuiApplication::platformName(), "windows");
            QVERIFY(QDir::cleanPath(root_).startsWith(QDir::cleanPath(QDir::tempPath()) + "/hc-book-desktop-", Qt::CaseInsensitive));
            QCOMPARE(QDir(hc::settings::Paths().directory_), QDir(root_));
            QCOMPARE(QDir(hc::settings::DocumentPaths().directory_), QDir(root_));
            QCOMPARE(QDir(hc::defaults::edit::BookCoversDirectory()), QDir(root_ + "/covers"));
            QCOMPARE(QDir(hc::defaults::edit::ComicCacheDirectory()), QDir(root_ + "/comic"));
            QCOMPARE(hc::defaults::edit::EpubStateDirectory(root_), root_ + "/epub-state");
            for (auto* W : QApplication::topLevelWidgets())
                if (auto* M = qobject_cast<QMainUI*>(W)) main_ = M;
            QVERIFY(main_);
            if (test_ == "performance") {
                start_.start();
                qApp->installEventFilter(this);
            }
            if (!second_) {
                QVERIFY(!BookService::Existing());
                QVERIFY(!QFileInfo::exists(root_ + "/meta/library.db"));
                QVERIFY(samples(root_, test_));
            }
            if (test_ == "privateReading") qApp->setProperty("privateReading", true);
            Theme::instance().setScheme(Theme::Scheme::Light);
            main_->showNormal();
            const auto Area = main_->screen()->availableGeometry();
            const auto Size = QSize(1920,1000).boundedTo(Area.size());
            main_->resize(Size);
            main_->move(Area.topLeft());
            QTRY_VERIFY_WITH_TIMEOUT(main_->findChild<CWorkspaceUi*>() && main_->Workspaces(), 5000);
            if (!smoke_) {
                QVERIFY2(ActivateTestWindow(shell()), "HyperCommander could not become foreground window");
                // 시험 PC에 떠 있는 다른 프로그램의 '항상 위' 창이 뷰어를 덮을 수 있다. 우리 창을 그 위에 둔다.
                SetWindowPos(shell(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                QVERIFY(front(shell()));
            }
            if (test_ == "performance") {
                if (!second_) start_.restart();
                tick_ = start_.elapsed();
                pulse_.setTimerType(Qt::PreciseTimer);
                connect(&pulse_, &QTimer::timeout, this, &BookDesktop::sampleDelay);
                pulse_.start(5);
            }
            service_ = &BookService::Instance();
            QCOMPARE(QDir(service_->Locations().configDirectory_), QDir(root_));
            QCOMPARE(QDir(service_->Locations().coverDirectory_), QDir(root_ + "/covers"));
            QCOMPARE(service_->Locations().privateReading_, test_ == "privateReading");
            connect(service_, &BookService::failed, this, [](const QString& Reason) { qWarning() << "Book service:" << Reason; });
            connect(service_->Store(), &Library::coverReady, this, [this](RequestId, const QString& Key, const QImage& Image) {
                if (!Image.isNull()) covers_.insert(Key);
            });

            if (!second_) {
                auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
                General["restoreWorkspace"] = true;
                QVERIFY(hc::settings::AppSettings().Put(hc::settings::Section::General, General));
                auto* Controller = main_->findChild<CWorkspaceUi*>();
                QVERIFY(Controller);
                CWorkspaceUi::CreateRequest Request;
                Request.name_ = "서적";
                Request.icon_ = "book";
                Request.kind_ = hc::ui::workspace::Template::Books;
                Request.resumeLast_ = false;
                Request.withFiles_ = false;
                auto Space = Controller->Fill(Request);
                for (auto& Panel : Space.panels_) for (auto& Tab : Panel.tabs_)
                    Tab.location_ = {hc::storage::LocatorKind::Local, QDir::toNativeSeparators(root_).toStdString()};
                auto* New = main_->Workspaces()->Add(Space);
                QVERIFY(New && main_->Workspaces()->Switch(New->Id()));
            }
            auto* Set = CPanelSet::Of(main_);
            QVERIFY(Set && Set->Count() == 2);
            left_ = Set->At(0);
            right_ = Set->At(1);
            QTRY_VERIFY_WITH_TIMEOUT(BookPanel::Current(left_) && BookPanel::Current(left_)->IsShelf(), 5000);
            shelf_ = BookPanel::Current(left_)->findChild<B::ShelfPage*>();
            QVERIFY(shelf_ && shelf_->isVisible());
            if (!second_ && test_ != "firstRun") {
                QVERIFY(configure());
                if (test_ != "performance") {
                    QTRY_VERIFY_WITH_TIMEOUT(work("달빛 식당").volumes_.size() == 3 && tile("달빛 식당"), 9000);
                }
            }
        }

        void cleanup()
        {
            qApp->removeEventFilter(this);
            pulse_.stop();
            // 실패한 순간의 화면 전체를 남긴다.
            const auto Shots = qEnvironmentVariable("HC_BOOK_FULL");
            if (!smoke_ && QTest::currentTestFailed() && !Shots.isEmpty())
                capture(shell()).save(Shots + "/fail-" + test_ + ".png");
            if (!closing_ && main_ && main_->isVisible()) {
                if (doc()) qInfo() << "last viewer" << doc()->Details().host_.processId_ << doc()->StatusLeft() << book();
                main_->RequestExit();
                QVERIFY2(QTest::qWaitFor([&] { return !main_ || !main_->isVisible(); }, 4000), "HC did not close");
            }
        }

        void firstRun()
        {
            QTRY_VERIFY_WITH_TIMEOUT(button(shelf_, "다른 폴더 고르기…"), 3000);
            QVERIFY(service_->Current().folders_.isEmpty());
            if (smoke_) {
                // 본체 PC에서는 마우스나 키를 보내지 않는다. 실제 저장소와 표지까지 짧게 확인한다.
                QVERIFY(configure());
            } else {
                QVERIFY(click(button(shelf_, "다른 폴더 고르기…")));
                QTRY_VERIFY_WITH_TIMEOUT(shelf_->window()->findChild<B::FolderDialog*>(), 2000);
                auto* Box = shelf_->window()->findChild<B::FolderDialog*>();
                QTRY_VERIFY(front(windowOf(Box)));
                auto* Path = Box->findChild<QLineEdit*>("bookFolderPath");
                QVERIFY(click(Path));
                QTRY_VERIFY(Path->hasFocus());
                QVERIFY(type(windowOf(Box), books_));
                QTRY_COMPARE(Path->text(), books_);
                QVERIFY(click(button(Box, "bookAccept")));
            }
            QTRY_VERIFY_WITH_TIMEOUT(work("달빛 식당").volumes_.size() == 3 && tile("달빛 식당"), 6500);
            QCOMPARE(catalog().works_.size(), 1);
            QVERIFY(shelf_->Capture().grouped_);
            auto V = part("달빛 식당");
            QVERIFY(!V.id_.isEmpty() && !V.coverKey_.isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(covers_.contains(V.coverKey_), 4500);
            QVERIFY(QFileInfo(root_ + "/meta/library.db").size() > 0);
            if (smoke_) {
                qInfo() << "SMOKE real window, start, scan, grouped series, real cover. No native input.";
                return;
            }
            QVERIFY(select("달빛 식당"));
            QTRY_VERIFY_WITH_TIMEOUT(button(right_, "volume." + V.id_) && button(right_, "bookResume"), 3000);
            QVERIFY(click(button(right_, "4점")));
            QTRY_COMPARE(work("달빛 식당").rating_, 4);
            QVERIFY(QFile::copy(root_ + "/new.cbz", books_ + "/신간.cbz"));
            QTRY_VERIFY_WITH_TIMEOUT(!part("신간").id_.isEmpty() && tile("신간"), 10000);
            auto R = V.reading_;
            R.position_.page_ = 3;
            R.position_.progress_ = .25;
            R.state_ = ReadState::Reading;
            R.lastReadMs_ = QDateTime::currentMSecsSinceEpoch();
            QVERIFY(change(SetReading{V.id_, R}));
            const auto NewName = books_ + "/달빛 식당 새이름 1권.cbz";
            QVERIFY(QFile::rename(V.path_, NewName));
            QTRY_VERIFY_WITH_TIMEOUT(QDir::fromNativeSeparators(byId(V.id_).path_) == NewName, 10000);
            int Stars = 0;
            const auto Saved = stored(V.id_, &Stars);
            QCOMPARE(Saved.reading_.position_.page_, 3);
            QCOMPARE(Stars, 4);
        }

        void readComic()
        {
            const auto Id = part("달빛 식당").id_;
            QVERIFY(select("달빛 식당", 2));
            QVERIFY(ready(Id) && focus(true));
            const auto Initial = page();
            QVERIFY(press({VK_NEXT}));
            QTRY_VERIFY(page() > Initial);
            const auto First = page();
            QVERIFY(press({VK_SPACE}));
            QTRY_VERIFY(page() > First);
            const auto Second = page();
            QVERIFY(point(doc(), doc()->rect().center(), 0));
            QTRY_VERIFY(page() > Second);
            const auto Saved = page();
            QTest::qWait(2300);
            QCOMPARE(stored(Id).reading_.position_.page_, Saved);
            QVERIFY(closeBook());
            QVERIFY(select("달빛 식당") && focus(false));
            QVERIFY(press({VK_RETURN}));
            QVERIFY(ready(Id) && focus(true));
            QTRY_COMPARE(page(), Saved);
            const auto Target = tabId();
            const int Count = right_->TabCount();
            QVERIFY(press({VK_END}));
            QTRY_VERIFY(book()["finished"].toBool());
            QVERIFY(press({VK_NEXT}));
            QTest::qWait(350);
            // 480×250 끝 카드, 40/48px 도구 줄. 표지가 있는 카드의 별 세 개를 누른다.
            auto* Surface = doc()->findChild<QtPluginViewerSurface*>();
            QVERIFY(Surface && Surface->width() >= 480);
            const auto Center = Surface->rect().center();
            QVERIFY(point(Surface, Center + QPoint(-11, -26)));
            if (!QTest::qWaitFor([&] { return work("달빛 식당").rating_ == 3; }, 1300)) {
                // 다음 권 표지가 아직 없는 경우 제목과 별점이 112px 왼쪽에 있다.
                QVERIFY(point(Surface, Center + QPoint(-123, -26)));
                QTRY_COMPARE(work("달빛 식당").rating_, 3);
            }
            // 별을 누른 뒤에도 선택한 별에 초점이 남을 수 있으므로 다음 권 단추를 직접 누른다.
            QVERIFY(point(Surface, Center + QPoint(180, 88)));
            QVERIFY(ready(part("달빛 식당", 2).id_));
            QCOMPARE(tabId(), Target);
            QCOMPARE(right_->TabCount(), Count);
            QVERIFY(press({VK_OEM_6}));
            QVERIFY(ready(part("달빛 식당", 3).id_));
            QVERIFY(press({VK_OEM_4}));
            QVERIFY(ready(part("달빛 식당", 2).id_));
            QCOMPARE(tabId(), Target);
            QCOMPARE(right_->TabCount(), Count);
        }

        void privateReading()
        {
            const auto V = part("달빛 식당");
            const auto Before = stored(V.id_);
            QCOMPARE(Before.id_, V.id_);
            const auto Stars = work("달빛 식당").rating_;
            QVERIFY(select("달빛 식당", 2));
            QVERIFY(ready(V.id_, true) && focus(true));
            const auto Current = view()["reading"].toObject()["page"].toInt();
            QVERIFY(press({VK_NEXT}));
            QTRY_VERIFY(view()["reading"].toObject()["page"].toInt() > Current);
            QVERIFY(press({VK_END}));
            QTest::qWait(300);
            QVERIFY(press({VK_NEXT}));
            QTest::qWait(400);
            auto* Surface = doc()->findChild<QtPluginViewerSurface*>();
            QVERIFY(Surface && Surface->width() >= 480);
            // 표지 유무에 따른 두 별점 위치를 모두 눌러 개인 읽기에서 기록되지 않음을 검사한다.
            QVERIFY(point(Surface, Surface->rect().center() + QPoint(-11, -26)));
            QVERIFY(point(Surface, Surface->rect().center() + QPoint(-123, -26)));
            QTest::qWait(2200);
            QVERIFY(!book().contains("position") && !book()["finished"].toBool());
            QVERIFY(press({VK_ESCAPE}));
            QTest::qWait(100);
            if (doc()) QVERIFY(closeBook());
            int Rating = -1;
            const auto After = stored(V.id_, &Rating);
            QCOMPARE(After.id_, Before.id_);
            QCOMPARE(After.reading_.lastReadMs_, Before.reading_.lastReadMs_);
            QCOMPARE(After.reading_.state_, Before.reading_.state_);
            QCOMPARE(After.reading_.position_.page_, Before.reading_.position_.page_);
            QCOMPARE(After.reading_.position_.progress_, Before.reading_.position_.progress_);
            QCOMPARE(Rating, Stars);
        }

        void readFormats()
        {
            const auto Novel = QStringLiteral("골목 끝 책방");
            const auto Comic = QStringLiteral("달빛 식당");
            const auto Pdf = QStringLiteral("처음 배우는 네트워크");
            const auto Web = QStringLiteral("퇴근길 고양이");
            QTRY_VERIFY_WITH_TIMEOUT(catalog().volumeCount_ == 6, 7000);
            const auto Id = part(Novel).id_;
            QVERIFY(select(Novel, 2));
            QVERIFY(ready(Id) && focus(true));
            QCOMPARE(page(), 0);
            // Ctrl+Alt+Right는 본체의 '다음 곡' 전역 키가 먼저 받는다. 화면 넘김 키로 다음 장까지 간다.
            for (int I = 0; I < 40 && page() != 1; ++I) {
                QVERIFY(press({VK_NEXT}));
                QTest::qWait(250);
            }
            QTRY_COMPARE_WITH_TIMEOUT(page(), 1, 5000);
            QTRY_VERIFY_WITH_TIMEOUT(!byId(Id).reading_.position_.locator_.isEmpty()
                && byId(Id).reading_.position_.page_ == 1, 5000);
            const auto Locator = stored(Id).reading_.position_.locator_;
            QVERIFY(!Locator.isEmpty());
            QVERIFY(closeBook());
            QTRY_VERIFY(tile(Novel) && tile(Novel)->accessibleName().contains('%'));
            QVERIFY(select(Novel) && press({VK_RETURN}) && ready(Id));
            QTRY_COMPARE(page(), 1);
            QCOMPARE(pos()["locator"].toString(), Locator);
            QVERIFY(closeBook());

            const auto Toon = part(Web);
            QVERIFY(Toon.kind_ == Kind::Webtoon && Toon.episodic_);
            QVERIFY(select(Web, 2) && ready(Toon.id_) && focus(true));
            QVERIFY(press({VK_OEM_6}));
            QTRY_COMPARE(page(), 1);
            QVERIFY(doc()->StatusLeft().contains("화"));
            QVERIFY(press({VK_OEM_4}));
            QTRY_COMPARE(page(), 0);
            QVERIFY(closeBook());

            // 자동 묶음은 형식마다 다르다. 사용자의 시리즈 고치기로 다른 형식을 이웃 권으로 만든다.
            const auto First = part(Comic), Next = part(Pdf);
            QVERIFY(First.kind_ == Kind::Comic && Next.kind_ == Kind::Pdf);
            QVERIFY(change(FixSeries{"혼합 시리즈", {{First.id_, "1"}, {Next.id_, "2"}}}));
            QTRY_COMPARE(work("혼합 시리즈").volumes_.size(), 2);
            QVERIFY(select("혼합 시리즈", 2) && ready(First.id_) && focus(true));
            const auto Tab = tabId();
            QVERIFY(press({VK_OEM_6}));
            QVERIFY(ready(Next.id_) && focus(true));
            QCOMPARE(tabId(), Tab);
            QCOMPARE(pos()["pageCount"].toInt(), 8);
            QVERIFY(press({VK_NEXT}));
            QTRY_VERIFY(page() > 0);
            QTRY_VERIFY_WITH_TIMEOUT(byId(Next.id_).reading_.position_.page_ > 0, 5000);
        }

        void epubShots()
        {
            const auto Output = qEnvironmentVariable("HC_BOOK_FULL");
            QVERIFY(QDir::isAbsolutePath(Output) && QDir().mkpath(Output));
            QCOMPARE(main_->size(), QSize(1920,1000));
            const QJsonObject Profile{{"schemaVersion",1}, {"books",QJsonObject{}},
                {"global", QJsonObject{{"columns",0},{"layout","paginated"},{"size",19},{"width",1200}}}};
            QVERIFY(writeFile(hc::defaults::edit::EpubReadingFile(root_), QJsonDocument(Profile).toJson()));
            QTRY_VERIFY_WITH_TIMEOUT(catalog().volumeCount_ == 6, 7000);
            const auto Shot = [&](const QString& Name) {
                QTest::qWait(500);
                if (!front(shell())) return false;
                const auto Image = capture(shell());
                return Image.size() == QSize(1920,1000) && Image.save(QDir(Output).filePath(Name + ".png"));
            };
            QVERIFY(select("골목 끝 책방", 2) && ready(part("골목 끝 책방").id_));
            QTRY_COMPARE(shelf_->Capture().layout_, Layout::Both);
            QTRY_COMPARE_WITH_TIMEOUT(view()["epub"].toObject()["readingProfile"].toObject()["layout"].toString(), "paginated", 5000);
            QVERIFY(Shot("Epub"));
            QVERIFY(click(button(main_, "뷰어 넓게")));
            QTRY_VERIFY(shelf_->Capture().layout_ == Layout::ReadWide && right_->width() > 1400);
            QVERIFY(ready(part("골목 끝 책방").id_));
            // 단 수는 '자동'이다. 좁으면 한 단, 넓으면 두 단으로 보이는지는 그림으로 대조한다.
            QCOMPARE(view()["epub"].toObject()["readingProfile"].toObject()["columns"].toInt(-1), 0);
            QVERIFY(Shot("ReadWide"));
        }

        void performance()
        {
            QVERIFY2(QTest::qWaitFor([&] { return painted_ >= 0; }, 15000), "No actual book tile painted");
            auto First = painted_;
            if (second_) {
                FILETIME Born{}, Exit{}, Kernel{}, User{}, Now{};
                QVERIFY(GetProcessTimes(GetCurrentProcess(), &Born, &Exit, &Kernel, &User));
                GetSystemTimeAsFileTime(&Now);
                const auto Time = [](FILETIME T) { return (qint64(T.dwHighDateTime) << 32) + T.dwLowDateTime; };
                First += (Time(Now) - Time(Born)) / 10000 - start_.elapsed();
            }
            if (!second_) {
                QTRY_COMPARE_WITH_TIMEOUT(catalog().volumeCount_, 2000, 60000);
                sampleDelay();
                pulse_.stop();
                const QJsonObject Result{{"first", First},{"scan",start_.elapsed()},{"stalls",stalls_},{"max",maxDelay_}};
                QVERIFY(writeFile(root_ + "/metric.json", QJsonDocument(Result).toJson()));
                qInfo().noquote() << "books=2000 first run" << QJsonDocument(Result).toJson(QJsonDocument::Compact);
                QVERIFY(main_->SaveWorkspace());
                return;
            }
            pulse_.stop();
            QTRY_COMPARE(catalog().volumeCount_, 2000);
            QFile File(root_ + "/metric.json");
            QVERIFY(File.open(QIODevice::ReadOnly));
            const auto M = QJsonDocument::fromJson(File.readAll()).object();
            QVERIFY(M.contains("stalls"));
            const auto Cpu = []() -> qint64 {
                FILETIME Born{}, Exit{}, Kernel{}, User{};
                if (!GetProcessTimes(GetCurrentProcess(), &Born, &Exit, &Kernel, &User)) return -1;
                const auto Time = [](FILETIME T) { return (qint64(T.dwHighDateTime) << 32) + T.dwLowDateTime; };
                return (Time(Kernel) + Time(User)) / 10000;
            };
            QTest::qWait(800);
            // qWait는 10 ms마다 깨어난다. 앱만 도는 이벤트 루프에서 5초씩 재고 파일 화면과 견준다.
            QHash<QString, int> Changed;
            QObject Counting;
            for (auto* Item : main_->findChildren<QAction*>())
                connect(Item, &QAction::changed, &Counting, [&Changed, Item] { ++Changed[Item->property("hc.commandId").toString() + "|" + Item->text()]; });
            const auto Measure = [&](const char* Name) {
                Changed.clear();
                const auto Start = Cpu();
                QEventLoop Loop;
                QTimer::singleShot(5000, Qt::PreciseTimer, &Loop, &QEventLoop::quit);
                Loop.exec();
                const auto Spent = Cpu() - Start;
                qInfo() << "idle" << Name << "cpu_ms" << Spent << "per 5 s" << "action changes" << Changed;
                return Spent;
            };
            QElapsedTimer Idle;
            Idle.start();
            qint64 Used = 0;
            for (int I = 0; I < 5; ++I) Used += Measure("books");
            const auto Span = Idle.elapsed();
            // 가만히 있는 동안 명령을 껐다 켜면 메뉴와 기능 키를 계속 다시 그린다.
            QVERIFY2(Changed.isEmpty(), qPrintable(QStringList(Changed.keys()).join(", ")));
            QVERIFY(Used >= 0);
            QVERIFY(press({VK_CONTROL, VK_SHIFT, '1'}));
            QTRY_VERIFY(!left_->isVisible());
            for (int I = 0; I < 3; ++I) Measure("files");
            qInfo().noquote() << "books=2000 first_ms=" << M["first"].toInteger() << "scan_ms=" << M["scan"].toInteger()
                << "gaps_over_50ms=" << M["stalls"].toInteger() << "max_gap_ms=" << M["max"].toInteger()
                << "second_ms=" << First << "idle_ms=" << Span << "cpu_ms=" << Used
                << "cpu_one_core_pct=" << 100. * Used / Span;
        }

    private:
        // 표준 모달 대화상자가 exec() 안에서 기다려도 확인을 누르지 않고 Esc로만 닫는다.
        bool cancelDialog(WORD Code, const QString& Expected)
        {
            QTimer Timer;
            QPointer<QWidget> Box;
            bool Matched = false, Sent = false;
            connect(&Timer, &QTimer::timeout, this, [&] {
                if (Sent) return;
                auto* W = QApplication::activeModalWidget();
                if (!W) W = QApplication::activeWindow();
                if (!W || W == main_ || !front(windowOf(W))) return;
                Box = W;
                QString Text = W->windowTitle();
                for (auto* Label : W->findChildren<QLabel*>()) Text += Label->text();
                Matched = Text.contains(Expected);
                traceFocus("dialog");
                Sent = key(windowOf(W), {VK_ESCAPE});
            });
            Timer.start(60);
            return press({Code}) && QTest::qWaitFor([&] {
                return Sent && (!Box || !Box->isVisible()) && front(shell());
            }, 4500) && Matched;
        }

    private slots:
        void keys()
        {
            const auto Name = QStringLiteral("달빛 식당");
            QTRY_COMPARE(catalog().volumeCount_, 6);
            const auto Id = part(Name).id_;
            QVERIFY(select(Name) && focus(false));
            QPointer<QWidget> Initial = QApplication::focusWidget();
            QVERIFY(press({VK_TAB}));
            QTRY_VERIFY(front(shell()) && focused() && QApplication::focusWidget() != Initial);
            traceFocus("tab");
            QVERIFY(press({VK_SHIFT, VK_TAB}));
            QTRY_VERIFY(Initial && QApplication::focusWidget() == Initial);
            QVERIFY(focus(false));
            const auto Korean = LoadKeyboardLayoutW(L"00000412", KLF_NOTELLSHELL);
            QVERIFY2(Korean, "VM needs Korean IME");
            const auto Previous = ActivateKeyboardLayout(Korean, 0);
            QVERIFY(Previous);
            auto Restore = qScopeGuard([&] { ActivateKeyboardLayout(Previous, 0); });
            QVERIFY(press({VK_CONTROL, 'F'}));
            auto* Find = main_->findChild<QWidget*>("hc.mainFind");
            QVERIFY(Find);
            QTRY_VERIFY(front(shell()) && focused() && (Find == QApplication::focusWidget()
                || Find->isAncestorOf(QApplication::focusWidget())));
            auto* Edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
            QVERIFY(Edit && NativeFocusReaches(Edit));
            auto* Label = main_->findChild<hc::ui::workspace::CInputStateLabel*>();
            QVERIFY(Label);
            Label->Refresh();
            if (!Label->accessibleName().endsWith("한글")) QVERIFY(press({VK_HANGUL}));
            QTRY_VERIFY(Label->accessibleName().endsWith("한글"));
            for (WORD Code : { 'E','K','F','Q','L','C' }) {
                QVERIFY(press({Code}));
                QTest::qWait(60);
            }
            // 달은 확정, 빛은 아직 조합 중이다.
            QTRY_VERIFY(Edit->text() == "달" && BookPanel::Current(left_)->Search() == "달빛"
                && tile(Name) && !tile("퇴근길 고양이"));
            for (int I = 0; I < 3 && Edit->hasFocus(); ++I) {
                QVERIFY(press({VK_ESCAPE}));
                QTest::qWait(160);
            }
            QVERIFY(focus(false));
            QTRY_VERIFY(tile("퇴근길 고양이") && BookPanel::Current(left_)->Search().isEmpty());
            QVERIFY(select(Name) && press({VK_CONTROL, 'Q'}));
            QVERIFY(ready(Id) && focus(false));
            const auto Tab = tabId();
            QVERIFY(select("퇴근길 고양이") && ready(part("퇴근길 고양이").id_));
            QCOMPARE(tabId(), Tab);
            QVERIFY(focus(false) && press({VK_CONTROL, 'Q'}));
            QTRY_VERIFY(!shelf_->Capture().follow_ && !doc());
            QCOMPARE(stored(Id).reading_.lastReadMs_, 0);
            QVERIFY(select("처음 배우는 네트워크") && focus(false));
            QVERIFY(cancelDialog(VK_F4, "책 정보 편집"));
            QVERIFY(select(Name) && focus(false) && press({VK_F3}));
            HWND Separate = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT(([&] {
                for (auto* Surface : main_->findChildren<QtPluginViewerSurface*>()) {
                    const auto Details = Surface->Details();
                    if (!Details.host_.processId_ || !Surface->IsReady() || Surface->window() == main_) continue;
                    auto* Window = GetForegroundWindow();
                    DWORD Pid = 0;
                    GetWindowThreadProcessId(Window, &Pid);
                    if (Window != shell() && (Window == windowOf(Surface) || Pid == Details.host_.processId_)) {
                        Separate = Window;
                        return focused() != nullptr;
                    }
                }
                return false;
            })(), 8000);
            QVERIFY(key(Separate, {VK_MENU, VK_F4}));
            QTRY_VERIFY(front(shell()) && !IsWindowVisible(Separate));
            QVERIFY(select(Name, 2) && ready(Id) && focus(true));
            QVERIFY(press({VK_CONTROL, 'D'}));
            QTRY_COMPARE(view()["reading"].toObject()["bookmark"].toObject()["page"].toInt(-1), page());
            QVERIFY(focus(true) && press({VK_CONTROL, VK_MENU, VK_SHIFT, VK_LEFT}));
            QVERIFY(focus(false));
            QVERIFY(press({VK_F11}));
            QTRY_VERIFY(main_->Solo()->Fullscreen().Active() && right_->isVisible());
            QVERIFY(front(shell()) && focused() && press({VK_F11}));
            QTRY_VERIFY(!main_->Solo()->Fullscreen().Active());
            // 책장에서 한 번 누르면 책 정보로 바뀌므로 키로만 돌아온다.
            QVERIFY(focus(true) && press({VK_CONTROL, VK_MENU, VK_SHIFT, VK_LEFT}) && focus(false));
            QVERIFY(press({VK_CONTROL, VK_MENU, VK_F9}));
            QTRY_VERIFY(main_->Solo()->IsHidden(left_) && right_->isVisible());
            // 책장에서 켜도 바로 쪽을 넘길 수 있어야 한다.
            const auto Before = page();
            QVERIFY(focus(true) && press({VK_NEXT}));
            QTRY_VERIFY(page() > Before);
            QVERIFY(press({VK_CONTROL, VK_MENU, VK_F9}));
            QTRY_VERIFY(left_->isVisible() && right_->isVisible());
            QVERIFY(focus(true) && press({VK_CONTROL, VK_MENU, VK_SHIFT, VK_LEFT}));
            QVERIFY(focus(false) && press({VK_CONTROL, VK_MENU, VK_SHIFT, VK_RIGHT}));
            QVERIFY(focus(true) && press({VK_CONTROL, VK_MENU, VK_SHIFT, VK_LEFT}) && focus(false));
            // 오른쪽이 책 정보여도 같은 키로 오간다.
            QVERIFY(select(Name));
            QTRY_VERIFY(!doc());
            QVERIFY(focus(false) && press({VK_CONTROL, VK_MENU, VK_SHIFT, VK_RIGHT}));
            QTRY_VERIFY(CPanelSet::Of(main_)->Active() == right_ && QApplication::focusWidget()
                && right_->isAncestorOf(QApplication::focusWidget()) && focused());
            QVERIFY(press({VK_CONTROL, VK_MENU, VK_SHIFT, VK_LEFT}) && focus(false));
        }

        void dragDrop()
        {
            auto* Tree = shelf_->findChild<QListWidget*>("bookTree");
            QVERIFY(Tree && Tree->isVisible());
            const auto Row = [&](const QString& Name) {
                const auto Items = Tree->findItems(Name, Qt::MatchExactly);
                return Items.isEmpty() ? QPoint(-1,-1) : Tree->visualItemRect(Items.first()).center();
            };
            const auto Submit = [&](const QString& Name) {
                if (!QTest::qWaitFor([&] {
                    auto* W = QApplication::activeModalWidget();
                    return W && front(windowOf(W)) && button(W, "bookAccept");
                }, 2000)) return false;
                auto* Box = QApplication::activeModalWidget();
                if (!Name.isEmpty()) {
                    auto* Edit = Box->findChild<QLineEdit*>();
                    if (!click(Edit) || !QTest::qWaitFor([&] { return Edit->hasFocus(); }, 1500)
                        || !key(windowOf(Box), {VK_CONTROL, 'A'}) || !type(windowOf(Box), Name)
                        || !QTest::qWaitFor([&] { return Edit->text() == Name; }, 1500)) return false;
                }
                return click(button(Box, "bookAccept")) && QTest::qWaitFor([&] { return front(shell()); }, 2000);
            };
            const auto Context = [&](const QString& Name, const QString& Action) {
                const auto Pos = Row(Name);
                if (!Tree->viewport()->rect().contains(Pos) || !point(Tree->viewport(), Pos, -1)) return false;
                if (!QTest::qWaitFor([] { return QApplication::activePopupWidget() != nullptr; }, 1500)) return false;
                auto* Menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                if (Menu) for (auto* Item : Menu->actions())
                    if (Item->text() == Action) return point(Menu, Menu->actionGeometry(Item).center());
                return false;
            };
            const auto Title = QStringLiteral("달빛 식당");
            const auto Id = work(Title).id_;
            QVERIFY(Tree->viewport()->rect().contains(Row("내 책장")));
            QVERIFY(point(Tree->viewport(), Row("내 책장")) && Submit("저녁"));
            QTRY_VERIFY(catalog().shelves_.size() == 1 && Row("저녁").x() >= 0);
            QVERIFY(Tree->viewport()->rect().contains(Row("저녁")));
            QVERIFY(drag(tile(Title), Tree->viewport(), Row("저녁")));
            QTRY_VERIFY(catalog().shelves_.value(0).workIds_.contains(Id));
            auto* Undo = button(shelf_->findChild<QWidget*>("bookToast"), "되돌리기");
            QVERIFY(click(Undo));
            QTRY_VERIFY(catalog().shelves_.size() == 1 && catalog().shelves_.first().workIds_.isEmpty());
            QVERIFY(Context("저녁", "이름 바꾸기…") && Submit("아침"));
            QTRY_VERIFY(Row("아침").x() >= 0 && Row("저녁").x() < 0);
            QVERIFY(Context("아침", "지우기…") && Submit({}));
            QTRY_VERIFY(catalog().shelves_.isEmpty() && Row("아침").x() < 0);
            QVERIFY(tile(Title) && QFileInfo::exists(part(Title).path_));
        }

        void restart()
        {
            const auto StatePath = root_ + "/expected.json";
            if (!second_) {
                QTRY_COMPARE(catalog().volumeCount_, 4);
                QJsonArray Tabs;
                for (const auto& Title : QStringList{"퇴근길 고양이","달빛 식당"}) {
                    const auto Id = part(Title).id_;
                    QVERIFY(select(Title, 2) && ready(Id) && focus(true));
                    if (Title == "퇴근길 고양이") QVERIFY(press({VK_OEM_6}));
                    else QVERIFY(press({VK_NEXT}));
                    QTRY_VERIFY(page() > 0);
                    const int Saved = page();
                    QTRY_COMPARE_WITH_TIMEOUT(byId(Id).reading_.position_.page_, Saved, 5000);
                    QCOMPARE(stored(Id).reading_.position_.page_, Saved);
                    Tabs.append(QJsonObject{{"id",Id},{"tab",tabId()},{"page",Saved}});
                }
                QVERIFY(click(button(shelf_, "목록")));
                QTRY_COMPARE(shelf_->Capture().view_, View::List);
                auto* Tree = shelf_->findChild<QListWidget*>("bookTree");
                QVERIFY(Tree);
                const auto Items = Tree->findItems("읽는 중", Qt::MatchExactly);
                QVERIFY(Items.size() == 1 && point(Tree->viewport(), Tree->visualItemRect(Items.first()).center()));
                QTRY_COMPARE(shelf_->Capture().query_.category_, "reading");
                BookPanel::Current(left_)->SetSearch("달빛");
                QTRY_COMPARE(shelf_->Capture().query_.text_, "달빛");
                QVERIFY(writeFile(StatePath, QJsonDocument(Tabs).toJson()));
                QVERIFY(main_->SaveWorkspace());
                return;
            }

            QFile File(StatePath);
            QVERIFY(File.open(QIODevice::ReadOnly));
            const auto Tabs = QJsonDocument::fromJson(File.readAll()).array();
            QCOMPARE(Tabs.size(), 2);
            QTRY_COMPARE(shelf_->Capture().view_, View::List);
            QCOMPARE(shelf_->Capture().query_.category_, "reading");
            QCOMPARE(shelf_->Capture().query_.text_, "달빛");
            for (const auto Entry : Tabs) {
                const auto Tab = Entry.toObject();
                const auto Id = Tab["id"].toString();
                int Restored = -1;
                for (int I = 0; I < right_->TabCount(); ++I)
                    if (right_->DescribeTab(I).id_ == Tab["tab"].toString()) Restored = I;
                QVERIFY(Restored >= 0);
                QCOMPARE(right_->DescribeTab(Restored).bookView_["hc.book.volumeId"].toString(), Id);
                right_->ActivateTab(Restored);
                QVERIFY(ready(Id));
                QTRY_COMPARE(page(), Tab["page"].toInt());
            }
            const auto Id = activeId();
            const auto LastPage = page();
            const auto Pid = doc()->Details().host_.processId_;
            auto* Surface = doc()->findChild<QtPluginViewerSurface*>();
            QVERIFY(Surface);
            Surface->ForceStop();
            QTRY_VERIFY_WITH_TIMEOUT(doc() && doc()->CurrentState() == Document::State::Disconnected, 6500);
            doc()->Retry();
            QVERIFY(ready(Id));
            QVERIFY(doc()->Details().host_.processId_ != Pid);
            QTRY_COMPARE(page(), LastPage);
            const auto More = root_ + "/more";
            QVERIFY(batch(More, 650));
            QObject Watch;
            bool Running = false;
            Folder Extra{More};
            Extra.automatic_ = false;
            auto Current = service_->Current();
            Current.folders_.append(Extra);
            QString Problem;
            QVERIFY2(service_->Save(Current, Problem), qPrintable(Problem));
            // 훑기가 종료를 늦추는지는 훑지 않고 끝낸 시간과 견준다.
            const bool Quiet = qEnvironmentVariableIsSet("HC_BOOK_QUIET_EXIT");
            const auto Request = service_->Store()->Submit(Quiet ? hc::books::Request(Query{}) : hc::books::Request(Scan{Extra}));
            QVERIFY(Request);
            connect(service_->Store(), &Library::scanChanged, &Watch, [&](RequestId Serial, const ScanStatus& Status) {
                if (Serial == Request) Running = Status.running_;
            });
            QVERIFY(Quiet || QTest::qWaitFor([&] { return Running; }, 3500));
            QVERIFY(writeFile(root_ + "/closing", QByteArray::number(qulonglong(GetTickCount64()))));
            closing_ = true;
            QElapsedTimer Exit;
            Exit.start();
            const bool Closed = main_->RequestExit();
            const auto Asked = Exit.elapsed();
            const bool Pending = main_ && main_->property("hc.viewer.closePending").toBool();
            QTest::qWaitFor([&] { return !main_ || !main_->isVisible(); }, 10000);
            const auto Hidden = Exit.elapsed();
            qInfo() << "exit closed" << Closed << "asked" << Asked << "viewer pending" << Pending << "hidden" << Hidden
                    << "scan running" << Running;
            QVERIFY2(Hidden < 5000, "Window still visible on shutdown");
            // 부모가 자식 프로세스의 완전한 종료까지 다시 잰다.
        }

        void trouble()
        {
            const auto Title = QStringLiteral("여행");
            QTRY_VERIFY_WITH_TIMEOUT(!part(Title).id_.isEmpty() && !part("손상").id_.isEmpty(), 6000);
            const auto V = part(Title);
            const auto OldDir = books_ + "/before", NewDir = books_ + "/after";
            const auto File = NewDir + "/여행.cbz";
            const auto Away = root_ + "/away.cbz";
            QVERIFY(QDir::fromNativeSeparators(V.path_) == OldDir + "/여행.cbz");
            QVERIFY(QDir().rename(OldDir, NewDir));
            QTRY_VERIFY_WITH_TIMEOUT(QDir::fromNativeSeparators(byId(V.id_).path_) == File
                && byId(V.id_).availability_ == Availability::Ready, 9000);
            QVERIFY(select(Title, 2) && ready(V.id_) && focus(true));
            QVERIFY(press({VK_NEXT}));
            QTRY_VERIFY(page() > 0);
            const auto Saved = page();
            QTRY_COMPARE_WITH_TIMEOUT(byId(V.id_).reading_.position_.page_, Saved, 5000);
            // 뷰어가 연 압축 파일은 Windows가 옮기지 못하게 한다. 닫은 뒤에 옮긴다.
            QVERIFY(closeBook());
            bool Moved = false;
            for (int I = 0; I < 25 && !Moved; ++I) {
                Moved = MoveFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(File).utf16()),
                    reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Away).utf16()));
                const auto Code = GetLastError();
                if (Moved) qInfo() << "moved after" << I;
                else if (I % 8 == 0) qInfo() << "move error" << Code << QFileInfo::exists(File) << QFileInfo::exists(Away) << holders(File);
                if (!Moved) QTest::qWait(200);
            }
            QVERIFY2(Moved, "Closed book could not be moved out of the watched folder");
            QTRY_COMPARE_WITH_TIMEOUT(byId(V.id_).availability_, Availability::Missing, 9000);
            if (!button(right_, "옮긴 위치 찾기")) QVERIFY(select(Title, 2));
            QTRY_VERIFY(button(right_, "옮긴 위치 찾기") && button(right_, "파일 고르기…"));
            QVERIFY(QFile::rename(Away, File));
            QTRY_COMPARE_WITH_TIMEOUT(byId(V.id_).availability_, Availability::Ready, 9000);
            QTRY_VERIFY(!button(right_, "옮긴 위치 찾기"));
            QVERIFY(select(Title, 2) && ready(V.id_));
            QTRY_COMPARE(page(), Saved);
            QVERIFY(closeBook());
            QVERIFY(select(Title) && focus(false));
            QVERIFY(cancelDialog(VK_DELETE, "휴지통"));
            QVERIFY(QFileInfo::exists(File));
            const auto Damaged = part("손상");
            QCOMPARE(Damaged.availability_, Availability::Damaged);
            QCOMPARE(Damaged.readablePages_, 3);
            QVERIFY(select("손상", 2));
            QTRY_VERIFY(button(right_, "3쪽까지 읽기") && button(right_, "다시 읽기"));
            QVERIFY(click(button(right_, "3쪽까지 읽기")));
            QTRY_VERIFY_WITH_TIMEOUT(activeId() == Damaged.id_ && (book()["ready"].toBool()
                || book()["error"].toString() == "image-recovery-partial-directory"), 8000);
            if (!book()["ready"].toBool()) {
                // 호스트에서도 복구 안내가 나오면 왼쪽 기본 단추로 범위를 확인한다.
                auto* Surface = doc()->findChild<QtPluginViewerSurface*>();
                QVERIFY(Surface);
                for (int Offset : {55, 68, 40}) {
                    QVERIFY(point(Surface, Surface->rect().center() + QPoint(-134, Offset)));
                    if (QTest::qWaitFor([&] { return book()["ready"].toBool(); }, 850)) break;
                }
            }
            QVERIFY(ready(Damaged.id_));
            QVERIFY(press({VK_END}));
            QTRY_COMPARE(pos()["lastPage"].toInt(-1), 2);
            QVERIFY(closeBook());
            if (qEnvironmentVariableIsEmpty("HC_BOOK_7Z")) return;
            const auto Locked = part("잠금");
            QCOMPARE(Locked.availability_, Availability::Locked);
            QVERIFY(select("잠금", 2));
            const auto Password = [&]() -> QLineEdit* {
                for (auto* Edit : right_->findChildren<QLineEdit*>())
                    if (Edit->isVisible() && Edit->accessibleName() == "암호") return Edit;
                return nullptr;
            };
            QTRY_VERIFY(Password());
            QVERIFY(click(Password()));
            QTRY_VERIFY(Password() && Password()->hasFocus());
            QVERIFY(type(shell(), "314159") && press({VK_RETURN}));
            QVERIFY(ready(Locked.id_));
        }

    };
}

int RunBookDesktop(int Argc, char** Argv)
{
    hc::tests::desktop::BookDesktop Suite;
    return QTest::qExec(&Suite, Argc, Argv);
}

#include "tstBookDesktop.moc"
