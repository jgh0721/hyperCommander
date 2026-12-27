// tests/tstSmb.cpp, after the includes:
// #include "video/settingsCapture.hpp"
// settingsPagesCaptureUi(), just after QVERIFY(Stack):
// if (qEnvironmentVariableIsSet("HC_VIDEO_SETTINGS_CAPTURE")) return CaptureVideoSettings(Dialog, Categories, Stack, Colors, Out);
#pragma once

#include "UIs/settingsSearch.hpp"
#include "UniqueLibs/productFont.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include <fmwidgets/SettingsWidgets.h>
#include "UniqueLibs/video/videoCommands.hpp"
#include <QFontDatabase>
#include <fmstyle/ThemeManager.h>
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Menu.h>
#include <QAbstractItemView>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScopeGuard>
#include <QPainter>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTextStream>
#include <QtTest/QTest>

namespace hc::tests
{
    // offscreen은 Windows 글꼴보다 내장 고정폭 글꼴을 먼저 찾을 수 있다.
    // 빠른 보기와 환경 설정 양쪽 모두 창을 만들기 전에 같은 두 글꼴을 등록한다.
    class VideoCaptureFonts final
    {
    public:
        explicit VideoCaptureFonts(bool Enabled)
        {
            if (!Enabled || QGuiApplication::platformName() != "offscreen") return;
            const QDir Windows(qEnvironmentVariable("SystemRoot"));
            for (const auto* Face : {"Fonts/malgun.ttf", "Fonts/malgunbd.ttf"})
                ids_.append(QFontDatabase::addApplicationFont(Windows.filePath(Face)));
        }
        ~VideoCaptureFonts()
        {
            for (int Id : ids_) if (Id >= 0) QFontDatabase::removeApplicationFont(Id);
        }
        Q_DISABLE_COPY_MOVE(VideoCaptureFonts)
    private:
        QList<int> ids_;
    };
}

template<class DialogType, class SchemeManager>
void CaptureVideoSettings(DialogType& Dialog, QListWidget* Categories, QStackedWidget* Stack, SchemeManager* Colors, const QString& Out)
{
    const QDir Folder(Out);
    QVERIFY(QDir().mkpath(Out));
    auto& Theme = fm::style::ThemeManager::instance();
    const auto Original = Theme.scheme();
    const auto RestoreTheme = qScopeGuard([&] { Theme.setScheme(Original); });
    QStringList Errors;
    Dialog.resize(1312, 848);
    const auto Select = [&](const QString& Name) {
        for (int I = 0; I < Categories->count(); ++I) {
            auto* Item = Categories->item(I);
            if (Item->text() != Name || !Item->data(Qt::UserRole).isValid()) continue;
            Categories->setCurrentRow(I);
            Categories->scrollToItem(Item);
            QTest::qWait(120);
            return Stack->currentIndex() == Item->data(Qt::UserRole).toInt();
        }
        return false;
    };
    for (bool Dark : {false, true}) {
        // 제품의 ApplyFonts가 대화상자, 메뉴, 테마 글꼴을 순서대로 적용한다.
        const hc::theme::AreaFonts Fonts({});
        auto Scheme = Colors->ForMode(Dark);
        Scheme.Dialog_Font = Fonts.screen_;
        Scheme.Menu_Font = Fonts.menu_;
        emit Colors->sigColorSchemeChanged(Scheme);
        Theme.setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
        Dialog.activateWindow();
        QApplication::setActiveWindow(&Dialog);
        QTest::qWait(120);
        const QString Suffix = Dark ? "-dark" : "-light";
        QFile Data(Folder.filePath("metrics" + Suffix + ".tsv"));
        QVERIFY(Data.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream Rows(&Data);
        const auto Save = [&](const QString& Name, QWidget* Popup = nullptr) {
            if (!Popup && !Dialog.isActiveWindow()) QApplication::setActiveWindow(&Dialog);
            QTest::qWait(120);
            Rows << Name << "\tfont\t" << Dialog.fontInfo().family() << '\t' << Dialog.fontInfo().pixelSize()
                 << "\tactive\t" << Dialog.isActiveWindow() << "\tmenu\t" << QFontInfo(QApplication::font("QMenu")).family() << '\n';
            if (!Popup && !Dialog.isActiveWindow()) Errors << "inactive " + Name;
            if (Dialog.fontInfo().fixedPitch() || Dialog.fontInfo().pixelSize() != 15 ||
                (Dialog.fontInfo().family().compare("Malgun Gothic", Qt::CaseInsensitive) && Dialog.fontInfo().family() != "맑은 고딕"))
                Errors << Dialog.fontInfo().family();
            auto Image = Dialog.grab();
            if (Popup) {
                QPainter Painter(&Image);
                Painter.drawPixmap(Dialog.mapFromGlobal(Popup->mapToGlobal(QPoint())), Popup->grab());
            }
            QVERIFY(Image.save(Folder.filePath(Name + Suffix + ".png")));
            Rows << Name << "\tname\tx\ty\tw\th\tpx\tweight\tfg\tbg\ttext\n";
            for (auto* W : Dialog.template findChildren<QWidget*>()) {
                if (!W->isVisible()) continue;
                auto P = W->mapTo(&Dialog, QPoint());
                const auto* L = qobject_cast<QLabel*>(W);
                const auto* B = qobject_cast<QAbstractButton*>(W);
                const auto* C = qobject_cast<QComboBox*>(W);
                Rows << W->metaObject()->className() << '\t' << W->objectName() << '\t' << P.x() << '\t' << P.y()
                     << '\t' << W->width() << '\t' << W->height() << '\t' << W->fontInfo().pixelSize() << '\t'
                     << int(W->fontInfo().weight()) << '\t' << W->palette().color(W->foregroundRole()).name()
                     << '\t' << W->palette().color(W->backgroundRole()).name() << '\t'
                     << (L ? L->text() : B ? B->text() : C ? C->currentText() : QString()) << '\n';
            }
            Rows.flush();
        };
        if (!Dark && qFuzzyCompare(Dialog.devicePixelRatioF(), 1.0)) {
            QVERIFY(Select("오디오 도구"));
            Save("Audio");
        }
        const auto VideoItems = Categories->findItems("동영상", Qt::MatchExactly);
        QCOMPARE(VideoItems.size(), 1);
        auto* VideoItem = VideoItems.constFirst();
        if (!Dark) {
            QCOMPARE(VideoItem->data(hc::ui::SettingsSearch::NoticeRole).toString(), QString("새"));
            QCOMPARE(VideoItem->data(fm::ui::SettingsDelegate::Count).toString(), QString("새"));
        }
        QVERIFY(Select("동영상"));
        QVERIFY(!VideoItem->data(hc::ui::SettingsSearch::NoticeRole).isValid());
        QVERIFY(!VideoItem->data(fm::ui::SettingsDelegate::Count).isValid());
        for (int I = 0; I < Categories->count(); ++I) {
            if (Categories->item(I)->text() == "파일 패널") {
                Categories->scrollToItem(Categories->item(I), QAbstractItemView::PositionAtTop);
                break;
            }
        }
        Save("Settings");
        const auto Check = [&](const QString& Id, const QRect& Expected) {
            auto* Widget = Dialog.template findChild<QWidget*>(Id);
            QVERIFY2(Widget && Widget->isVisible(), qPrintable(Id));
            const QRect Got(Widget->mapTo(&Dialog, QPoint()), Widget->size());
            if (qAbs(Got.x() - Expected.x()) > 1 || qAbs(Got.y() - Expected.y()) > 1 ||
                qAbs(Got.width() - Expected.width()) > 1 || qAbs(Got.height() - Expected.height()) > 1)
                Errors << QString("%1%2 (%3,%4 %5x%6)").arg(Id, Suffix).arg(Got.x()).arg(Got.y()).arg(Got.width()).arg(Got.height());
        };
        Check("hc.settings.windowChrome", {0, 0, 1312, 32});
        Check("hc.settings.sidebar", {0, 32, 256, 752});
        Check("hc.settings.search", {16, 48, 224, 32});
        Check("frmFooter", {0, 784, 1312, 64});
        Check("btnCancel", {1030, 801, 82, 32});
        Check("btnApply", {1120, 801, 83, 32});
        Check("btnOK", {1211, 801, 85, 32});
        Check("hc.settings.video.quickAction", {449, 185, 310, 32});
        Check("hc.settings.video.viewerStart", {449, 367, 310, 32});
        Check("hc.settings.video.subtitleLanguages", {953, 185, 310, 32});
        Check("hc.settings.video.pipOnExit", {953, 455, 310, 32});
        auto* Status = Dialog.template findChild<QLabel*>("hc.settings.saveStatus");
        QVERIFY(Status);
        const auto& Palette = fm::style::themeColorsFor(Status);
        if (Status->palette().color(QPalette::WindowText) != Palette[fm::style::Token::Fg2] ||
            Status->fontInfo().pixelSize() != 12) Errors << "status font/color";
        const auto Selected = Categories->visualItemRect(Categories->currentItem());
        Rows << "selection\t동영상\t" << Categories->viewport()->mapTo(&Dialog, Selected.topLeft()).x() << '\t'
             << Categories->viewport()->mapTo(&Dialog, Selected.topLeft()).y() << '\t' << Selected.width() << '\t' << Selected.height() << '\n';
        if (Categories->fontInfo().pixelSize() != 15 || Theme.uiFontPx() != 15) Errors << "UI font";
        for (const QString Key : {QString("quickAction"), QString("pipOnExit")}) {
            auto* Box = Stack->currentWidget()->findChild<QComboBox*>("hc.settings.video." + Key);
            QVERIFY(Box);
            Box->setFocus();
            Box->showPopup();
            QTest::qWait(120);
            auto* Menu = Box->findChild<QMenu*>("video.choiceMenu");
            QVERIFY(Menu && Menu->isVisible());
            QCOMPARE(Menu->actions().size(), Box->count());
            Save("SettingsChoices-" + Key, Menu);
            // 메뉴 그림자를 제외한 실제 선택 목록의 영역을 비교한다.
            const auto Panel = static_cast<fm::ui::Menu*>(Menu)->panelRect();
            const QRect Popup(Dialog.mapFromGlobal(Menu->mapToGlobal(Panel.topLeft())), Panel.size());
            const QRect Expected = Key == "quickAction" ? QRect(449, 225, 310, 106) : QRect(953, 495, 310, 74);
            Rows << "Menu\t" << Key << '\t' << Popup.x() << '\t' << Popup.y() << '\t' << Popup.width() << '\t' << Popup.height() << '\n';
            if (qAbs(Popup.x() - Expected.x()) > 1 || qAbs(Popup.y() - Expected.y()) > 1 ||
                qAbs(Popup.width() - Expected.width()) > 1 || qAbs(Popup.height() - Expected.height()) > 1)
                Errors << Key + " menu";
            QTest::mouseMove(Menu, Menu->actionGeometry(Menu->actions()[1]).center());
            Save("Hover-" + Key, Menu);
            Box->hidePopup();
            QTest::qWait(60);
        }
        auto* Cancel = Dialog.template findChild<QPushButton*>("btnCancel");
        QVERIFY(Cancel);
        Cancel->setFocus();
        QTest::mousePress(Cancel, Qt::LeftButton);
        Save("Pressed");
        QTest::mouseRelease(Cancel, Qt::LeftButton, {}, QPoint(-5, -5));
        const auto Index = Categories->currentRow();
        QCOMPARE(Categories->item(Index - 1)->text(), QString("오디오 도구"));
        QCOMPARE(Categories->item(Index + 1)->text(), QString("프로세스 · 서비스"));
        QVERIFY(Select("키보드"));
        auto* Scope = Stack->currentWidget()->findChild<QComboBox*>("hc.keys.scope");
        auto* Commands = Stack->currentWidget()->findChild<QTableWidget*>("hc.keys.commands");
        QVERIFY(Scope && Commands);
        Scope->setCurrentText("동영상");
        QTest::qWait(200);
        Commands->scrollToTop();
        Save("Keys");
        auto* Editor = Stack->currentWidget()->findChild<QComboBox*>("hc.keys.command");
        QVERIFY(Editor);
        QCOMPARE(Editor->currentData().toString(), QString("hc.video.playPause"));
        int Count = 0;
        for (int I = 0; I < Commands->rowCount(); ++I) {
            if (Commands->isRowHidden(I)) continue;
            QVERIFY(Count < int(std::size(hc::video::ShortcutDefaults)));
            const auto& Shortcut = hc::video::ShortcutDefaults[Count];
            QCOMPARE(Commands->item(I, 1)->data(Qt::UserRole).toString(), QString::fromLatin1(Shortcut.id_));
            QCOMPARE(Commands->item(I, 3)->text(), QKeySequence(Shortcut.key_).toString());
            QVERIFY(!(Commands->item(I, 4)->flags() & Qt::ItemIsEnabled));
            if (Count && Commands->visualItemRect(Commands->item(I, 0)).bottom() >= Commands->viewport()->height()) {
                Commands->scrollToItem(Commands->item(I, 0), QAbstractItemView::PositionAtTop);
                Save("Keys-" + QString::number(Count + 1));
            }
            ++Count;
            for (int J = 0; J < Commands->columnCount(); ++J)
                if (auto* Item = Commands->item(I, J)) Rows << Item->text() << '\t';
            Rows << '\n';
        }
        QCOMPARE(Count, 30);
        if (Dark) {
            // 단독 모드의 전역 F11과 동영상의 F11은 같은 범위 안의 중복 지정이 아니다.
            auto* Capture = Stack->currentWidget()->findChild<fm::ui::KeyCaptureEdit*>("hc.keys.capture");
            auto* Assign = Stack->currentWidget()->findChild<QPushButton*>("hc.keys.assign");
            auto* Replace = Stack->currentWidget()->findChild<QPushButton*>("hc.keys.reassign");
            QVERIFY(Capture && Assign && Replace);
            const auto Fullscreen = Commands->findItems("hc.video.fullscreen", Qt::MatchExactly);
            QCOMPARE(Fullscreen.size(), 1);
            Commands->setCurrentCell(Fullscreen.first()->row(), 1);
            QCOMPARE(Editor->currentData().toString(), QString("hc.video.fullscreen"));
            const QKeySequence Key(Qt::Key_F11);
            Capture->setPending(Key);
            Capture->captured(Key);
            QVERIFY(Assign->isEnabled());
            QVERIFY(Replace->isHidden());
        }
    }
    Dialog.reject();
    const auto Seen = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["settingsPageNotices"].toArray();
    QVERIFY(Seen.contains("video-1"));
    DialogType Reopened(Dialog.parentWidget());
    auto* Navigation = Reopened.template findChild<QListWidget*>("lstOptCate");
    QVERIFY(Navigation);
    const auto Opened = Navigation->findItems("동영상", Qt::MatchExactly);
    QCOMPARE(Opened.size(), 1);
    QVERIFY(!Opened.first()->data(hc::ui::SettingsSearch::NoticeRole).isValid());
    Reopened.reject();
    QVERIFY2(Errors.isEmpty(), qPrintable(Errors.join(", ")));
}
