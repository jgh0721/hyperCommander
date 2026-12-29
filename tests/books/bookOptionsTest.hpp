#pragma once

/// UIs
#include "HyperCommander/UIs/bookOptions.hpp"
#include "HyperCommander/UIs/dlgOpts.hpp"
#include "HyperCommander/UIs/workspaceUi.hpp"

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmstyle/ThemeManager.h>
#include <QtTest>
#include <QScopeGuard>
#include <QAbstractButton>
#include <QListWidget>
#include <QLineEdit>
#include <QLabel>

namespace hc::tests
{
    // hc_smb_tests의 임시 설정과 테마를 사용한다. 시안의 경로는 위젯에만 전달한다.
    inline void BookOptions(QWidget* Main)
    {
        using namespace hc::books;
        auto& Config = hc::settings::AppSettings();
        const auto Saved = Config.CommittedObject().value("books");
        const auto Restore = qScopeGuard([&] {
            if (Config.CommittedObject().value("books") != Saved) {
                Config.Put(hc::settings::Section::Books, Saved);
                BookService::Applied();
            }
        });
        const auto Before = BookService::Existing();
        {
            auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
            QVERIFY(Bridge);
            auto* Controller = Bridge->Workspaces();
            QVERIFY(Controller);
            hc::ui::workspace::CreateRequest Request;
            Request.kind_ = hc::ui::workspace::Template::Books;
            Request.name_ = "서적";
            Request.icon_ = "book";
            Request.withFiles_ = Request.resumeLast_ = true;
            Request.folder_ = hc::settings::Paths().directory_;
            const auto Created = Controller->Fill(Request);
            const auto Loaded = hc::workspace::DecodeSession(hc::workspace::EncodeSession({Created.id_, {}, {Created}}));
            QVERIFY(Loaded.error_.isEmpty());
            const auto& Space = Loaded.state_.workspaces_.first();
            QCOMPARE(Space.layout_.Root().ratio_, (QList<double>{.57, .43}));
            QCOMPARE(Space.panels_[0].tabs_.size(), 2);
            QCOMPARE(Space.panels_[1].tabs_.size(), 1);
            QVERIFY(Space.panels_[0].tabs_[0].view_["system"].toObject()["resumeLast"].toBool());
            QCOMPARE(Space.panels_[1].tabs_[0].view_["system"].toObject()["kind"].toString(), "books.info");
        }
        QMainOpts Dialog(Main);
        Dialog.show();
        QTest::qWait(100);
        QCOMPARE(BookService::Existing(), Before);
        auto* Search = Dialog.findChild<QLineEdit*>("hc.settings.search");
        auto* Hits = Dialog.findChild<QListWidget*>("hc.settings.hits");
        QVERIFY(Search && Hits);
        Search->setText("CBZ");
        QTRY_VERIFY(!Hits->findItems("서적", Qt::MatchExactly).isEmpty());
        QCOMPARE(BookService::Existing(), Before);
        if (!Before) QVERIFY(!QFileInfo::exists(QDir(hc::settings::Paths().directory_).filePath("meta/library.db")));
        Dialog.ShowSearchPage("books");
        auto* Page = Dialog.findChild<hc::books::ui::SettingsPage*>("hc.settings.books");
        QVERIFY(Page && Page->isVisible());
        QVERIFY(BookService::Existing());
        auto* Table = Page->findChild<QTableWidget*>();
        QVERIFY(Table);
        QVERIFY(Table->property("hc.settings.aliases").toStringList().contains("전자책"));
        auto Value = Page->Capture();
        const auto Dir = qEnvironmentVariable("HC_BOOK_FULL");
        if (!Dir.isEmpty()) {
            using Theme = fm::style::ThemeManager;
            const auto Previous = Theme::instance().scheme();
            const auto RestoreScheme = qScopeGuard([Previous] { Theme::instance().setScheme(Previous); });
            Theme::instance().setScheme(qEnvironmentVariableIsSet("HC_BOOK_DARK") ? Theme::Scheme::Dark : Theme::Scheme::Light);
            Dialog.resize(1315, 924);
            QTest::qWait(150);
            if (auto* Categories = Dialog.findChild<QListWidget*>("lstOptCate")) Categories->scrollToTop();
            auto Display = Value;
            Display.folders_ = {{"D:/만화", {Kind::Comic, Kind::Webtoon}}, {"D:/책", {Kind::Epub, Kind::Pdf}},
                              {"//NAS/Comics", {Kind::Comic, Kind::Webtoon}}};
            Page->SetSettings(Display, {"D:/HyperCommander", "%LOCALAPPDATA%/HyperCommander/BookCovers", false}, 38 * 1024 * 1024);
            Page->SetFolderCounts({{"D:/만화", 5}, {"D:/책", 11}, {"//NAS/Comics", 4}});
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            QCOMPARE(Dialog.size(), QSize(1315, 924));
            QVERIFY(Dialog.grab().save(QDir(Dir).filePath("Settings.png")));
        }
        auto Invalid = Value;
        Invalid.folders_.append(hc::books::Folder{"relative"});
        Page->SetSettings(Invalid, BookService::Existing()->Locations(), 0);
        bool Warned = false;
        QTimer Prompt;
        QObject::connect(&Prompt, &QTimer::timeout, &Dialog, [&] {
            auto* Warning = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (Warning && Warning != &Dialog) {
                Warned = Warning->windowTitle().contains("서적");
                Warning->reject();
            }
        });
        Prompt.start(30);
        QVERIFY(!Dialog.SaveSettings());
        QVERIFY(Warned && Dialog.isVisible());
        QCOMPARE(Config.CommittedObject().value("books"), Saved);
        QCOMPARE(Page->Capture().folders_.last().path_, "relative");
        Value.grouped_ = !Value.grouped_;
        Page->SetSettings(Value, BookService::Existing()->Locations(), 0);
        QVERIFY(Dialog.SaveSettings());
        QCOMPARE(BookService::Read().grouped_, Value.grouped_);
        Value.grouped_ = !Value.grouped_;
        Page->SetSettings(Value, BookService::Existing()->Locations(), 0);
        QVERIFY(Dialog.SaveSettings());
        QCOMPARE(BookService::Read().grouped_, Value.grouped_);
        Prompt.stop();
        // 관리 요청은 해당 창의 피드백으로 끝나고 잘못된 백업도 설정 창은 닫지 않는다.
        QTemporaryDir Export;
        QVERIFY(Export.isValid());
        const auto WithStatus = [&](const QString& Part) {
            for (const auto* Label : Page->findChildren<QLabel*>())
                if (Label->text().contains(Part) && Label->toolTip() == Label->text()) return true;
            return false;
        };
        const auto File = Export.filePath("library.json");
        Page->requestSubmitted(Change{ExportLibrary{File}});
        // 다른 요청이 끝나더라도 미리 세기와 설정 본문의 결과가 섞이지 않아야 한다.
        for (auto* Button : Page->findChildren<QAbstractButton*>())
            if (Button->text().startsWith("추가")) { Button->click(); break; }
        auto* FolderBox = Page->window()->findChild<hc::books::ui::FolderDialog*>();
        QVERIFY(FolderBox);
        auto* Path = FolderBox->findChild<QLineEdit*>("bookFolderPath");
        QVERIFY(Path);
        Path->setText(Export.path());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(File).size() > 0, 10000);
        const auto PreviewReady = [&] {
            for (const auto* Label : FolderBox->findChildren<QLabel*>())
                if (Label->text().contains("찾은 책이 없습니다")) return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(PreviewReady(), 10000);
        FolderBox->reject();
        QTRY_VERIFY_WITH_TIMEOUT(WithStatus("내보냈습니다"), 10000);
        Page->requestSubmitted(Change{ImportLibrary{Export.filePath("missing.json")}});
        QTRY_VERIFY_WITH_TIMEOUT(WithStatus("실패"), 10000);
        QVERIFY(Dialog.isVisible());
        Value.askNext_ = !Value.askNext_;
        Page->SetSettings(Value, BookService::Existing()->Locations(), 0);
        Dialog.reject();
        QCOMPARE(hc::settings::AppSettings().CommittedObject().value("books"), Saved);
    }
}
